// Host-side smoke test for the ebook_reader engine C ABI.
// Build together with engine_crengine.cpp and crengine-ng's static library.
#include "engine.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <glob.h>
#include <string>
#include <vector>

static int failures = 0;

#define CHECK(cond, ...) do { \
    if (!(cond)) { std::fprintf(stderr, "FAIL: " __VA_ARGS__); std::fprintf(stderr, "\n"); ++failures; } \
} while (0)

struct Progress {
    int calls;
    unsigned last;
    bool monotonic;
    bool overflow;
};

static void progress_cb(void *user, unsigned pct)
{
    Progress *p = (Progress *)user;
    if (p->calls > 0 && pct < p->last)
        p->monotonic = false;
    if (pct > 100)
        p->overflow = true;
    p->last = pct;
    p->calls++;
}

static double now_ms()
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

static uint16_t rgb565(uint32_t color)
{
    unsigned r = (color >> 16) & 0xffu, g = (color >> 8) & 0xffu, b = color & 0xffu;
    return (uint16_t)(((r & 0xf8u) << 8) | ((g & 0xfcu) << 3) | (b >> 3));
}

static size_t non_bg_pixels(const uint16_t *px, size_t n, uint16_t bg)
{
    size_t c = 0;
    for (size_t i = 0; i < n; ++i)
        if (px[i] != bg)
            ++c;
    return c;
}

static uint64_t hash_pixels(const uint16_t *px, size_t n)
{
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0; i < n; ++i) {
        h ^= px[i] & 0xffu;
        h *= 1099511628211ull;
        h ^= px[i] >> 8;
        h *= 1099511628211ull;
    }
    return h;
}

static const char *base_name(const char *path)
{
    const char *s = std::strrchr(path, '/');
    return s ? s + 1 : path;
}

static int run_book(const char *path, int index, const int *expected_toc)
{
    ebook_style_t style = {360, 602, 22, 0x222222, 0xf8f0e0};
    ebook_result_t er = EBOOK_OK;
    double t0 = now_ms();
    ebook_engine_t *engine = ebook_engine_open(path, &style, &er);
    double t_open = now_ms() - t0;
    std::printf("BOOK %02d %s\n", index, base_name(path));
    if (!engine) {
        std::printf("  OPEN FAILED result=%d\n", (int)er);
        CHECK(false, "open failed for %s result=%d", path, (int)er);
        return -1;
    }
    const ebook_metadata_t *meta = ebook_engine_metadata(engine);
    CHECK(meta && meta->title[0], "missing title");
    CHECK(meta && meta->author[0], "missing author");
    CHECK(er == EBOOK_OK, "expected EBOOK_OK result, got %d", (int)er);
    size_t pages = ebook_engine_page_count(engine);
    size_t toc = ebook_engine_toc_count(engine);
    CHECK(pages > 0, "pages should be > 0");
    if (expected_toc && *expected_toc >= 0)
        CHECK((int)toc == *expected_toc, "toc count %zu != expected %d", toc, *expected_toc);
    std::printf("  meta title=[%s] author=[%s] lang=[%s] fmt=[%s] bytes=%llu\n",
                meta->title, meta->author, meta->language, meta->format,
                (unsigned long long)meta->file_size);
    std::printf("  pages=%zu toc=%zu open_ms=%.1f\n", pages, toc, t_open);
    CHECK(std::strcmp(meta->format, "EPUB") == 0, "format not EPUB");

    const size_t pixel_count = (size_t)style.width * style.height;
    std::vector<uint16_t> pixels(pixel_count);
    const uint16_t bg = rgb565(style.background_color);

    size_t probes[3] = {0, pages / 2, pages - 1};
    uint64_t hashes[3] = {0, 0, 0};
    for (int k = 0; k < 3; ++k) {
        size_t p = probes[k];
        if (k > 0 && p == probes[k - 1])
            continue;
        CHECK(ebook_engine_go_to_page(engine, p) == EBOOK_OK, "go_to_page %zu failed", p);
        CHECK(ebook_engine_current_page(engine) == p, "current page not %zu", p);
        Progress prog = {0, 0, true, false};
        double tr = now_ms();
        ebook_result_t rr = ebook_engine_render_page(engine, pixels.data(), pixel_count,
                                                     progress_cb, &prog);
        tr = now_ms() - tr;
        size_t ink = non_bg_pixels(pixels.data(), pixel_count, bg);
        hashes[k] = hash_pixels(pixels.data(), pixel_count);
        std::printf("  render page=%zu result=%d ink=%zu/%zu hash=%016llx progress=%d/%u "
                    "mono=%d render_ms=%.1f\n",
                    p, (int)rr, ink, pixel_count, (unsigned long long)hashes[k],
                    prog.calls, prog.last, prog.monotonic, tr);
        CHECK(rr == EBOOK_OK, "render page %zu result %d", p, (int)rr);
        CHECK(ink > pixel_count / 200, "page %zu appears blank (%zu ink px)", p, ink);
        CHECK(prog.calls >= 2 && prog.last == 100 && prog.monotonic && !prog.overflow,
              "render progress callback bad for page %zu", p);

        char loc[EBOOK_ENGINE_LOCATION_MAX];
        ebook_result_t lr = ebook_engine_get_location(engine, loc, sizeof(loc));
        CHECK(lr == EBOOK_OK, "get_location at %zu result %d", p, (int)lr);
        if (lr == EBOOK_OK) {
            size_t other = p == 0 ? pages - 1 : 0;
            CHECK(ebook_engine_go_to_page(engine, other) == EBOOK_OK, "moved away");
            bool clamped = true;
            ebook_result_t br = ebook_engine_go_to_location(engine, loc, &clamped);
            CHECK(br == EBOOK_OK, "go_to_location failed at %zu result %d", p, (int)br);
            CHECK(ebook_engine_current_page(engine) == p,
                  "location roundtrip page %zu -> %zu (clamped=%d)",
                  p, ebook_engine_current_page(engine), (int)clamped);
            std::printf("  location len=%zu roundtrip_page=%zu clamped=%d\n",
                        std::strlen(loc), ebook_engine_current_page(engine), (int)clamped);
        }
        if (k == 0 && toc > 0) {
            char label[128] = "";
            CHECK(ebook_engine_toc_get(engine, 0, label, sizeof(label)) == EBOOK_OK, "toc_get 0");
            CHECK(label[0] != 0, "toc label empty");
            CHECK(ebook_engine_go_to_toc(engine, toc - 1) == EBOOK_OK, "go_to_toc last");
            size_t last_page = ebook_engine_current_page(engine);
            std::printf("  toc0=[%s] toc_last_page=%zu\n", label, last_page);
            CHECK(last_page < pages, "toc_last_page out of range");
            CHECK(ebook_engine_go_to_page(engine, p) == EBOOK_OK, "return after toc");
        }
        if (k == 0 && toc == 0) {
            // no TOC books are not in this sample set; just note it
        }
    }
    if (pages > 2)
        CHECK(hashes[0] != hashes[2], "first and last page hash identical");
    {
        char desc[128] = "";
        CHECK(ebook_engine_describe_current(engine, desc, sizeof(desc)) == EBOOK_OK, "describe");
        CHECK(desc[0] != 0, "describe empty");
        std::printf("  describe=[%s]\n", desc);
    }
    // Style change: capture location, apply new font, re-layout, restore.
    {
        size_t target = pages / 2;
        CHECK(ebook_engine_go_to_page(engine, target) == EBOOK_OK, "pre-style goto");
        char loc_before[EBOOK_ENGINE_LOCATION_MAX] = "";
        ebook_result_t lr = ebook_engine_get_location(engine, loc_before, sizeof(loc_before));
        CHECK(lr == EBOOK_OK, "pre-style get_location %d", (int)lr);
        if (lr == EBOOK_OK) {
            ebook_style_t bigger = style;
            bigger.font_px = 26;
            bigger.text_color = 0xdddddd;
            bigger.background_color = 0x101010;
            double tstyle = now_ms();
            ebook_result_t sr = ebook_engine_set_style(engine, &bigger);
            double dt = now_ms() - tstyle;
            CHECK(sr == EBOOK_OK, "set_style result %d", (int)sr);
            size_t pages2 = ebook_engine_page_count(engine);
            CHECK(pages2 > 0, "pages after style 0");
            bool clamped = true;
            ebook_result_t br = ebook_engine_go_to_location(engine, loc_before, &clamped);
            CHECK(br == EBOOK_OK, "restore after style failed %d", (int)br);
            size_t restored = ebook_engine_current_page(engine);
            std::printf("  restyle font=26 theme=night pages=%zu->%zu restore_page=%zu clamped=%d\n",
                        pages, pages2, restored, (int)clamped);
            Progress prog = {0, 0, true, false};
            ebook_result_t rr = ebook_engine_render_page(engine, pixels.data(), pixel_count,
                                                         progress_cb, &prog);
            CHECK(rr == EBOOK_OK, "render after style failed %d", (int)rr);
            size_t ink = non_bg_pixels(pixels.data(), pixel_count, rgb565(bigger.background_color));
            CHECK(ink > pixel_count / 200, "night page appears blank");
            CHECK(ebook_engine_set_style(engine, &style) == EBOOK_OK, "restore style");
            CHECK(ebook_engine_page_count(engine) == pages, "restored page count mismatch");
            // A fresh location token must parse after restoring the original layout.
            CHECK(ebook_engine_go_to_page(engine, target) == EBOOK_OK, "post-style goto");
            char loc_after[EBOOK_ENGINE_LOCATION_MAX] = "";
            ebook_result_t ar = ebook_engine_get_location(engine, loc_after, sizeof(loc_after));
            CHECK(ar == EBOOK_OK, "post-style get_location %d", (int)ar);
            if (ar == EBOOK_OK)
                CHECK(std::strcmp(loc_after, loc_before) == 0,
                      "location string changed after style roundtrip: [%s] vs [%s]",
                      loc_before, loc_after);
            std::printf("  style_change_ms=%.1f\n", dt);
        }
    }
    ebook_engine_close(engine);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc < 4) {
        std::fprintf(stderr, "usage: %s FONT ON_OR_OFF EXPECTED_TOC_csv EPUB_GLOB\n", argv[0]);
        return 64;
    }
    const char *font = argv[1];
    setenv("EBOOK_FONT_PATH", font, 1);
    const char *expect_arg = argv[3];
    std::vector<int> expect_toc;
    {
        const char *p = expect_arg;
        while (*p) {
            expect_toc.push_back(std::atoi(p));
            const char *c = std::strchr(p, ',');
            if (!c)
                break;
            p = c + 1;
        }
    }
    glob_t g;
    std::memset(&g, 0, sizeof(g));
    int gr = glob(argv[4], 0, NULL, &g);
    CHECK(gr == 0 && g.gl_pathc > 0, "glob(%s) rc=%d count=%zu", argv[4], gr, g.gl_pathc);
    int rc = 0;
    size_t book_count = g.gl_pathc;
    for (size_t i = 0; i < book_count; ++i) {
        int expected = i < expect_toc.size() ? expect_toc[i] : -1;
        int r = run_book(g.gl_pathv[i], (int)i + 1, &expected);
        if (r != 0)
            rc = 1;
    }
    globfree(&g);
    std::printf("SUMMARY books=%zu failures=%d\n", book_count, failures);
    return failures ? 1 : rc;
}
