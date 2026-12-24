// Stage 0 host probe for ebook page-image candidates.
// Not part of the product build. Links against the same crengine-ng source
// build as the reader and uses the real page range / image source APIs.

#include "crengine.h"
#include "lvdocview.h"
#include "lvdocviewprops.h"
#include "lvfntman.h"
#include "crlog.h"
#include "ldomxrange.h"
#include "ldomnodecallback.h"
#include "lvimagesource.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>
#include <unistd.h>

static const int PAGE_W = 360;
static const int PAGE_H = 602;

struct Candidate {
    int page = 0;
    int index = 0;
    lvRect doc;
    lvRect win;
    int src_w = 0;
    int src_h = 0;
    bool decoded = false;
    long enum_us = 0;
    long decode_us = 0;
    long rss_kb = 0;
};

static long current_rss_kb()
{
    std::ifstream file("/proc/self/statm");
    long pages = 0;
    if (!(file >> pages))
        return 0;
    long page_size = sysconf(_SC_PAGESIZE);
    return page_size > 0 ? pages * page_size / 1024 : 0;
}

static long elapsed_us(std::chrono::steady_clock::time_point start)
{
    return (long)std::chrono::duration_cast<std::chrono::microseconds>(
               std::chrono::steady_clock::now() - start)
        .count();
}

class Collector final : public ldomNodeCallback {
public:
    Collector(LVDocView *view, int page, std::vector<Candidate> *out)
        : view_(view), page_(page), out_(out) {}

    void onText(ldomXRange *) override {}

    bool onElement(ldomXPointerEx *ptr) override
    {
        ldomNode *node = ptr->getNode();
        const lString32 name = node->getNodeName();
        if (name != lString32("img") && name != lString32("image"))
            return true;

        auto begin = std::chrono::steady_clock::now();
        Candidate c;
        c.page = page_;
        c.index = (int)out_->size();
        node->getAbsRect(c.doc);
        ldomXRange node_range(node);
        lvRect glyph_rect;
        if (node_range.getRectEx(glyph_rect) && glyph_rect.width() > 0 &&
            glyph_rect.height() > 0)
            c.doc = glyph_rect;
        lvPoint top_left(c.doc.left, c.doc.top);
        lvPoint bottom_right(c.doc.right, c.doc.bottom);
        c.win = c.doc;
        if (view_->docToWindowPoint(top_left))
            c.win.left = top_left.x, c.win.top = top_left.y;
        if (view_->docToWindowPoint(bottom_right, true))
            c.win.right = bottom_right.x, c.win.bottom = bottom_right.y;

        LVImageSourceRef image = node->getObjectImageSource();
        if (!image.isNull()) {
            c.src_w = image->GetWidth();
            c.src_h = image->GetHeight();
            std::vector<uint16_t> pixels((size_t)PAGE_W * PAGE_H, 0xffff);
            LVColorDrawBuf buffer(PAGE_W, PAGE_H, (lUInt8 *)pixels.data(), 16);
            int dx = PAGE_W;
            int dy = PAGE_H;
            if (c.src_w > 0 && c.src_h > 0) {
                double fit = std::min((double)PAGE_W / c.src_w, (double)PAGE_H / c.src_h);
                dx = std::max(1, (int)(c.src_w * fit + 0.5));
                dy = std::max(1, (int)(c.src_h * fit + 0.5));
            }
            auto decode_start = std::chrono::steady_clock::now();
            c.decoded = view_->drawImage(&buffer, image, (PAGE_W - dx) / 2,
                                         (PAGE_H - dy) / 2, dx, dy);
            c.decode_us = elapsed_us(decode_start);
            c.rss_kb = current_rss_kb();
        }
        c.enum_us = elapsed_us(begin);
        out_->push_back(c);
        return true;
    }

private:
    LVDocView *view_;
    int page_;
    std::vector<Candidate> *out_;
};

int main(int argc, char **argv)
{
    if (argc < 2) {
        std::fprintf(stderr, "usage: image_probe BOOK.epub [PAGES_TO_SCAN]\n");
        return 2;
    }
    const char *font = std::getenv("EBOOK_FONT_PATH");
    if (!font || !*font || access(font, R_OK) != 0) {
        std::fprintf(stderr, "EBOOK_FONT_PATH is not readable\n");
        return 2;
    }
    CRLog::setLogger(NULL);
    if (!InitFontManager(lString8::empty_str, false) ||
        !fontMan->RegisterFont(lString8(font))) {
        std::fprintf(stderr, "font manager init failed\n");
        return 2;
    }

    LVDocView view(16, true);
    view.setMinFontSize(8);
    view.setMaxFontSize(160);
    view.setViewMode(DVM_PAGES, 1);
    view.setStatusMode(0, false, false, false, false, false, false, false, false);
    CRPropRef props = LVCreatePropsContainer();
    props->setInt(PROP_FONT_SIZE, 18);
    props->setInt(PROP_PAGE_MARGIN_TOP, 12);
    props->setInt(PROP_PAGE_MARGIN_BOTTOM, 12);
    props->setInt(PROP_PAGE_MARGIN_LEFT, 12);
    props->setInt(PROP_PAGE_MARGIN_RIGHT, 12);
    props->setString(PROP_FONT_FACE, lString8("Source Han Sans SC"));
    view.propsApply(props);
    view.setTextColor(0x202020);
    view.setBackgroundColor(0xf8f4e8);
    view.Resize(PAGE_W, PAGE_H);

    auto load_start = std::chrono::steady_clock::now();
    if (!view.LoadDocument(argv[1], false)) {
        std::fprintf(stderr, "LoadDocument failed\n");
        return 3;
    }
    int pages = view.getPageCount();
    if (pages <= 0) {
        view.Render(0, 0);
        pages = view.getPageCount();
    }
    long load_ms = elapsed_us(load_start) / 1000;
    std::printf("book=%s pages=%d load_ms=%ld rss_kb=%ld scan=%s\n", argv[1],
                pages, load_ms, current_rss_kb(),
                argc >= 3 ? argv[2] : "all");
    if (pages <= 0) {
        std::printf("RESULT NO_PAGES\n");
        return 4;
    }
    int scan_limit = argc >= 3 ? std::atoi(argv[2]) : pages;
    if (scan_limit < pages)
        pages = scan_limit;

    std::vector<Candidate> candidates;
    long scan_us = 0;
    int image_pages = 0;
    for (int p = 0; p < pages; ++p) {
        auto begin = std::chrono::steady_clock::now();
        if (!view.goToPage(p, false))
            continue;
        LVRef<ldomXRange> range = view.getPageDocumentRange(p);
        int count_before = (int)candidates.size();
        if (!range.isNull()) {
            Collector collect(&view, p, &candidates);
            range->forEach(&collect);
        }
        if ((int)candidates.size() != count_before) {
            ++image_pages;
            LVRef<ldomXRange> count_range = view.getPageDocumentRange(p);
            int api_count = count_range.isNull() ? 0 : view.getPageImageCount(count_range);
            lvRect page_rect;
            view.getPageRectangle(p, page_rect);
            std::printf("page=%d candidates=%d api_count=%d page_rect=[%d,%d,%d,%d]\n", p,
                        (int)candidates.size() - count_before, api_count,
                        page_rect.left, page_rect.top, page_rect.right, page_rect.bottom);
        }
        scan_us += elapsed_us(begin);
    }

    std::printf("SUMMARY pages_scanned=%d image_pages=%d image_nodes=%zu scan_ms=%ld rss_kb=%ld\n",
                pages, image_pages, candidates.size(), scan_us / 1000, current_rss_kb());
    int shown = 0;
    for (const Candidate &c : candidates) {
        if (shown++ >= 24)
            break;
        std::printf("IMG page=%d idx=%d doc=[%d,%d,%d,%d] win=[%d,%d,%d,%d] src=%dx%d decoded=%d enum_us=%ld decode_us=%ld rss_kb=%ld\n",
                    c.page, c.index, c.doc.left, c.doc.top, c.doc.right, c.doc.bottom,
                    c.win.left, c.win.top, c.win.right, c.win.bottom, c.src_w, c.src_h,
                    (int)c.decoded, c.enum_us, c.decode_us, c.rss_kb);
    }
    int decoded = 0;
    long total_decode_us = 0;
    for (const Candidate &c : candidates) {
        if (!c.decoded)
            continue;
        ++decoded;
        total_decode_us += c.decode_us;
    }
    std::printf("RESULT candidates=%zu decoded=%d decode_total_ms=%ld peak_rss_kb=%ld\n",
                candidates.size(), decoded, total_decode_us / 1000, current_rss_kb());
    return candidates.empty() ? 5 : (decoded == (int)candidates.size() ? 0 : 6);
}
