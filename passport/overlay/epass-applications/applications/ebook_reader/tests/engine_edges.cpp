// Host-side edge/robustness checks for the ebook_reader engine C ABI.
#include "engine.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

static int failures = 0;
#define CHECK(cond, ...) do { \
    if (!(cond)) { std::fprintf(stderr, "FAIL: " __VA_ARGS__); std::fprintf(stderr, "\n"); ++failures; } \
} while (0)

static const ebook_style_t kStyle = {360, 602, 22, 0x222222, 0xf8f0e0};

static uint16_t rgb565(uint32_t color)
{
    unsigned r = (color >> 16) & 0xffu, g = (color >> 8) & 0xffu, b = color & 0xffu;
    return (uint16_t)(((r & 0xf8u) << 8) | ((g & 0xfcu) << 3) | (b >> 3));
}

static size_t ink_count(const uint16_t *px, size_t n, uint32_t background)
{
    uint16_t bg = rgb565(background);
    size_t count = 0;
    for (size_t i = 0; i < n; ++i)
        if (px[i] != bg)
            ++count;
    return count;
}

static bool rendered_nonblank(ebook_engine_t *engine, size_t page)
{
    size_t n = (size_t)kStyle.width * kStyle.height;
    std::vector<uint16_t> px(n);
    CHECK(ebook_engine_go_to_page(engine, page) == EBOOK_OK, "go_to_page(%zu)", page);
    int calls = 0;
    auto cb = [](void *user, unsigned pct) { (void)pct; (*(int *)user)++; };
    ebook_result_t r = ebook_engine_render_page(engine, px.data(), n, cb, &calls);
    CHECK(r == EBOOK_OK, "render page %zu result %d", page, (int)r);
    size_t ink = ink_count(px.data(), n, kStyle.background_color);
    std::printf("    page=%zu render=%d ink=%zu progress_calls=%d\n", page, (int)r, ink, calls);
    CHECK(ink > n / 500, "page %zu blank ink=%zu", page, ink);
    return true;
}

static void expect_book(const char *label, const char *path, bool require_toc)
{
    std::printf("CASE %s\n", label);
    ebook_result_t r = EBOOK_ERR_STATE;
    ebook_engine_t *e = ebook_engine_open(path, &kStyle, &r);
    CHECK(e != NULL, "%s did not open (%d)", label, (int)r);
    if (!e)
        return;
    CHECK(r == EBOOK_OK, "%s result=%d", label, (int)r);
    size_t pages = ebook_engine_page_count(e);
    size_t toc = ebook_engine_toc_count(e);
    const ebook_metadata_t *m = ebook_engine_metadata(e);
    std::printf("  pages=%zu toc=%zu title=[%s] fmt=[%s] author=[%s]\n",
                pages, toc, m ? m->title : "", m ? m->format : "", m ? m->author : "");
    CHECK(pages > 0, "%s pages=0", label);
    if (require_toc)
        CHECK(toc > 0, "%s toc=0", label);
    rendered_nonblank(e, 0);
    if (pages > 1)
        rendered_nonblank(e, pages - 1);
    // Out of range and invalid API arguments must fail cleanly.
    CHECK(ebook_engine_go_to_page(e, pages) == EBOOK_ERR_STATE, "go_to_page(pages) accepted");
    CHECK(ebook_engine_toc_get(e, toc, NULL, 0) == EBOOK_ERR_ARGUMENT, "toc_get bad args");
    char tiny[3] = {'x', 'x', 'x'};
    if (toc > 0) {
        CHECK(ebook_engine_toc_get(e, 0, tiny, sizeof(tiny)) == EBOOK_OK, "toc_get tiny buffer");
        CHECK(tiny[1] == 0, "toc_get tiny buffer not terminated");
    } else {
        CHECK(ebook_engine_toc_get(e, 0, tiny, sizeof(tiny)) == EBOOK_ERR_STATE,
              "toc_get on empty TOC");
    }
    CHECK(ebook_engine_go_to_toc(e, toc) == EBOOK_ERR_STATE, "go_to_toc out of range");
    char smallloc[3] = {'x', 'x', 'x'};
    CHECK(ebook_engine_get_location(e, smallloc, sizeof(smallloc)) == EBOOK_ERR_STATE,
          "small location buffer should fail without overflow");
    CHECK(smallloc[2] == 'x', "small location buffer overrun");
    ebook_result_t bad = ebook_engine_go_to_location(e, "this is not an xpointer", NULL);
    CHECK(bad != EBOOK_OK, "garbage location accepted");
    ebook_result_t bad2 = ebook_engine_go_to_location(e, "/body/notexist[999]/text().1", NULL);
    CHECK(bad2 != EBOOK_OK, "nonexistent xpointer accepted");
    CHECK(ebook_engine_render_page(e, NULL, 1, NULL, NULL) == EBOOK_ERR_ARGUMENT, "render null");
    uint16_t dummy[4];
    CHECK(ebook_engine_render_page(e, dummy, 4, NULL, NULL) == EBOOK_ERR_ARGUMENT,
          "render small capacity");
    ebook_style_t invalid = kStyle;
    invalid.font_px = 0;
    CHECK(ebook_engine_set_style(e, &invalid) == EBOOK_ERR_ARGUMENT, "invalid style accepted");
    size_t before = ebook_engine_page_count(e);
    CHECK(ebook_engine_set_style(e, &kStyle) == EBOOK_OK, "same style should be OK");
    CHECK(ebook_engine_page_count(e) == before, "same style changed page count");
    ebook_engine_close(e);
}

int main(int argc, char **argv)
{
    if (argc != 4) {
        std::fprintf(stderr, "usage: %s FONT FIXTURE_DIR REAL_IMAGE_SPINE_EPUB\n", argv[0]);
        return 64;
    }
    const char *font = argv[1], *dir = argv[2], *image_only = argv[3];
    setenv("EBOOK_FONT_PATH", font, 1);

    // Invalid arguments and filesystem failures.
    {
        ebook_result_t r = EBOOK_OK;
        CHECK(ebook_engine_open(NULL, &kStyle, &r) == NULL && r == EBOOK_ERR_ARGUMENT, "null path");
        r = EBOOK_OK;
        ebook_style_t bad = kStyle;
        bad.width = 1;
        CHECK(ebook_engine_open("/nonexistent", &bad, &r) == NULL && r == EBOOK_ERR_ARGUMENT,
              "bad style");
        r = EBOOK_OK;
        CHECK(ebook_engine_open("/no/such/book.epub", &kStyle, &r) == NULL && r == EBOOK_ERR_IO,
              "missing file err=%d", (int)r);
        r = EBOOK_OK;
        CHECK(ebook_engine_open(dir, &kStyle, &r) == NULL && r == EBOOK_ERR_IO, "directory err=%d",
              (int)r);
        const char *notbook = "/tmp/ebook_notbook.md";
        FILE *fp = std::fopen(notbook, "w");
        if (fp) { std::fputs("hello\n", fp); std::fclose(fp); }
        r = EBOOK_OK;
        CHECK(ebook_engine_open(notbook, &kStyle, &r) == NULL && r == EBOOK_ERR_UNSUPPORTED,
              "unsupported extension err=%d", (int)r);
        const char *broken = "/tmp/ebook_broken.epub";
        fp = std::fopen(broken, "wb");
        if (fp) {
            const char junk[] = "PK\x03\x04 this is not a zip archive, only junk bytes\n";
            std::fwrite(junk, 1, sizeof(junk) - 1, fp);
            std::fclose(fp);
        }
        r = EBOOK_OK;
        ebook_engine_t *be = ebook_engine_open(broken, &kStyle, &r);
        std::printf("CASE broken epub -> %s result=%d\n", be ? "opened" : "rejected", (int)r);
        CHECK(be == NULL, "junk epub should not open");
        CHECK(r == EBOOK_ERR_INVALID_BOOK || r == EBOOK_ERR_UNSUPPORTED || r == EBOOK_ERR_IO,
              "junk epub unexpected result %d", (int)r);
        ebook_engine_close(be);
        ebook_engine_close(NULL);

        // A simple UTF-8 TXT through the same engine.
        const char *txt = "/tmp/ebook_sample.txt";
        fp = std::fopen(txt, "wb");
        if (fp) {
            for (int i = 0; i < 60; ++i)
                std::fputs("Chapter text for the electronic ink screen. 中文测试段落，用于检查 TXT 排版。\n", fp);
            std::fclose(fp);
        }
        r = EBOOK_OK;
        ebook_engine_t *te = ebook_engine_open(txt, &kStyle, &r);
        std::printf("CASE txt -> open=%d result=%d\n", te != NULL, (int)r);
        CHECK(te != NULL, "TXT open failed result=%d", (int)r);
        if (te) {
            CHECK(ebook_engine_page_count(te) > 0, "TXT pages=0");
            const ebook_metadata_t *m = ebook_engine_metadata(te);
            std::printf("  txt pages=%zu toc=%zu fmt=[%s] title=[%s]\n",
                        ebook_engine_page_count(te), ebook_engine_toc_count(te),
                        m->format, m->title);
            CHECK(std::strcmp(m->format, "TXT") == 0, "TXT format=%s", m->format);
            CHECK(ebook_engine_page_count(te) > 0, "TXT page count");
            rendered_nonblank(te, 0);
            ebook_engine_close(te);
        }
    }

    std::string base(dir);
    std::string fixture_path;
    fixture_path = base + "/reflow2.epub";
    expect_book("reflow2", fixture_path.c_str(), true);
    fixture_path = base + "/reflow3.epub";
    expect_book("reflow3", fixture_path.c_str(), true);
    fixture_path = base + "/fixed3.epub";
    expect_book("fixed3", fixture_path.c_str(), false);

    // Non-standard image-only spine: must fail cleanly, not crash or hang.
    for (int i = 0; i < 2; ++i) {
        std::string spine_path = base + "/image_spine3.epub";
        const char *path = i == 0 ? spine_path.c_str() : image_only;
        ebook_result_t r = EBOOK_OK;
        ebook_engine_t *e = ebook_engine_open(path, &kStyle, &r);
        std::printf("CASE image-spine %s -> %s result=%d\n", i == 0 ? "small" : "real",
                    e ? "opened" : "rejected", (int)r);
        CHECK(e == NULL, "image spine should be rejected cleanly");
        CHECK(r == EBOOK_ERR_UNSUPPORTED || r == EBOOK_ERR_INVALID_BOOK,
              "image spine unexpected result %d", (int)r);
        ebook_engine_close(e);
    }

    std::printf("EDGE SUMMARY failures=%d\n", failures);
    return failures ? 1 : 0;
}
