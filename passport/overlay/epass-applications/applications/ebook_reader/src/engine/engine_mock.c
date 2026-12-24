#include "engine.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>

#ifndef EBOOK_MOCK_RENDER_DELAY_MS
#define EBOOK_MOCK_RENDER_DELAY_MS 0u
#endif

#define MOCK_PAGE_COUNT 12u
#define MOCK_TOC_COUNT 4u

struct ebook_engine {
    ebook_metadata_t metadata;
    ebook_style_t style;
    size_t page;
    size_t pages;
    char path[PATH_MAX];
};

static uint16_t rgb565(uint32_t c)
{
    unsigned r = (c >> 16) & 0xffu, g = (c >> 8) & 0xffu, b = c & 0xffu;
    return (uint16_t)(((r & 0xf8u) << 8) | ((g & 0xfcu) << 3) | (b >> 3));
}

static void fill_rect(uint16_t *pixels, int width, int height, int x, int y, int w, int h,
                      uint16_t color)
{
    if (x < 0) {
        w += x;
        x = 0;
    }
    if (y < 0) {
        h += y;
        y = 0;
    }
    if (x + w > width)
        w = width - x;
    if (y + h > height)
        h = height - y;
    if (w <= 0 || h <= 0)
        return;
    for (int row = y; row < y + h; ++row) {
        uint16_t *line = pixels + (size_t)row * (size_t)width;
        for (int col = x; col < x + w; ++col)
            line[col] = color;
    }
}

static bool valid_style(const ebook_style_t *style)
{
    return style && style->width >= 120 && style->width <= 4096 &&
           style->height >= 120 && style->height <= 4096 &&
           style->font_px >= 8 && style->font_px <= 160;
}

ebook_engine_t *ebook_engine_open(const char *path, const ebook_style_t *style,
                                  ebook_result_t *result)
{
    if (result)
        *result = EBOOK_OK;
    if (!path || !*path || !valid_style(style)) {
        if (result)
            *result = EBOOK_ERR_ARGUMENT;
        return NULL;
    }
    const char *dot = strrchr(path, '.');
    bool epub = dot && !strcasecmp(dot, ".epub");
    bool txt = dot && !strcasecmp(dot, ".txt");
    if (!epub && !txt) {
        if (result)
            *result = EBOOK_ERR_UNSUPPORTED;
        return NULL;
    }
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) {
        if (result)
            *result = EBOOK_ERR_IO;
        return NULL;
    }
    ebook_engine_t *engine = calloc(1, sizeof(*engine));
    if (!engine) {
        if (result)
            *result = EBOOK_ERR_MEMORY;
        return NULL;
    }
    if (strlen(path) >= sizeof(engine->path)) {
        free(engine);
        if (result)
            *result = EBOOK_ERR_ARGUMENT;
        return NULL;
    }
    strcpy(engine->path, path);
    engine->style = *style;
    engine->pages = MOCK_PAGE_COUNT;
    engine->page = 0;
    const char *base = strrchr(path, '/');
    base = base ? base + 1 : path;
    size_t base_len = strlen(base);
    size_t stem_len = dot && dot >= base ? (size_t)(dot - base) : base_len;
    if (stem_len >= sizeof(engine->metadata.title))
        stem_len = sizeof(engine->metadata.title) - 1;
    memcpy(engine->metadata.title, base, stem_len);
    engine->metadata.title[stem_len] = 0;
    snprintf(engine->metadata.author, sizeof engine->metadata.author, "%s", "Sample Author");
    snprintf(engine->metadata.language, sizeof engine->metadata.language, "%s", "zh-CN");
    snprintf(engine->metadata.format, sizeof engine->metadata.format, "%s", epub ? "EPUB" : "TXT");
    engine->metadata.file_size = (uint64_t)st.st_size;
    return engine;
}

void ebook_engine_close(ebook_engine_t *engine)
{
    free(engine);
}

const ebook_metadata_t *ebook_engine_metadata(const ebook_engine_t *engine)
{
    return engine ? &engine->metadata : NULL;
}

ebook_result_t ebook_engine_set_style(ebook_engine_t *engine, const ebook_style_t *style)
{
    if (!engine || !valid_style(style))
        return EBOOK_ERR_ARGUMENT;
    engine->style = *style;
    if (engine->page >= engine->pages)
        engine->page = engine->pages - 1;
    return EBOOK_OK;
}

size_t ebook_engine_page_count(const ebook_engine_t *engine)
{
    return engine ? engine->pages : 0;
}

size_t ebook_engine_current_page(const ebook_engine_t *engine)
{
    return engine ? engine->page : 0;
}

ebook_result_t ebook_engine_go_to_page(ebook_engine_t *engine, size_t page)
{
    if (!engine)
        return EBOOK_ERR_ARGUMENT;
    if (page >= engine->pages)
        return EBOOK_ERR_STATE;
    engine->page = page;
    return EBOOK_OK;
}

static void mock_wait(unsigned ms)
{
    if (!ms)
        return;
    struct timespec ts = {.tv_sec = ms / 1000u, .tv_nsec = (long)(ms % 1000u) * 1000000L};
    nanosleep(&ts, NULL);
}

ebook_result_t ebook_engine_render_page(ebook_engine_t *engine, uint16_t *pixels,
                                        size_t pixel_capacity,
                                        ebook_render_progress_t progress, void *progress_user)
{
    if (!engine || !pixels)
        return EBOOK_ERR_ARGUMENT;
    size_t needed = (size_t)engine->style.width * (size_t)engine->style.height;
    if (pixel_capacity < needed)
        return EBOOK_ERR_ARGUMENT;
    uint16_t bg = rgb565(engine->style.background_color);
    uint16_t fg = rgb565(engine->style.text_color);
    uint16_t accent = rgb565(0x62a0ea);
    for (size_t i = 0; i < needed; ++i)
        pixels[i] = bg;
    if (progress)
        progress(progress_user, 0);
    mock_wait((unsigned)EBOOK_MOCK_RENDER_DELAY_MS / 3u);

    int w = engine->style.width, h = engine->style.height;
    int margin = w / 14;
    int y = h / 14;
    int font = engine->style.font_px;
    /* A page-shaped skeleton: a chapter bar and slanted text blocks. */
    fill_rect(pixels, w, h, margin, y, w - margin * 2, 2, accent);
    y += font * 2;
    int heading_w = (w - margin * 2) * 3 / 5;
    fill_rect(pixels, w, h, margin, y, heading_w, font > 8 ? font / 2 : 4, fg);
    y += font + font / 2;
    int row = 0;
    while (y + font <= h - margin / 2) {
        int line_w = (w - margin * 2) * (row % 5 == 4 ? 58 : 94) / 100;
        fill_rect(pixels, w, h, margin, y, line_w, font > 8 ? font / 3 : 3, fg);
        y += font + font / 2;
        row++;
    }
    /* A small bottom marker varies with the page so page swaps are visible. */
    fill_rect(pixels, w, h, w - margin - w / 10, h / 2,
              w / 10, ((int)engine->page + 1) * (h / 3) / (int)engine->pages, accent);
    if (progress)
        progress(progress_user, EBOOK_MOCK_RENDER_DELAY_MS ? 55u : 100u);
    mock_wait((unsigned)EBOOK_MOCK_RENDER_DELAY_MS / 3u);
    if (progress)
        progress(progress_user, 100);
    mock_wait((unsigned)EBOOK_MOCK_RENDER_DELAY_MS / 3u);
    return EBOOK_OK;
}

size_t ebook_engine_page_image_count(const ebook_engine_t *engine)
{
    (void)engine;
    return 0;
}

ebook_result_t ebook_engine_render_page_image(const ebook_engine_t *engine, size_t index,
                                              uint16_t *pixels, size_t pixel_capacity,
                                              int width, int height)
{
    (void)engine;
    (void)index;
    (void)pixels;
    (void)pixel_capacity;
    (void)width;
    (void)height;
    return EBOOK_ERR_UNSUPPORTED;
}

size_t ebook_engine_toc_count(const ebook_engine_t *engine)
{
    return engine ? MOCK_TOC_COUNT : 0;
}

ebook_result_t ebook_engine_toc_get(const ebook_engine_t *engine, size_t index,
                                    char *label, size_t capacity)
{
    if (!engine || !label || !capacity)
        return EBOOK_ERR_ARGUMENT;
    label[0] = 0;
    if (index >= MOCK_TOC_COUNT)
        return EBOOK_ERR_STATE;
    switch (index) {
    case 0: snprintf(label, capacity, "%s", "封面"); break;
    case 1: snprintf(label, capacity, "%s", "第一章 · 正文示例"); break;
    case 2: snprintf(label, capacity, "%s", "第二章 · 插图示例"); break;
    default: snprintf(label, capacity, "%s", "后记"); break;
    }
    return EBOOK_OK;
}

ebook_result_t ebook_engine_go_to_toc(ebook_engine_t *engine, size_t index)
{
    if (!engine)
        return EBOOK_ERR_ARGUMENT;
    if (index >= MOCK_TOC_COUNT)
        return EBOOK_ERR_STATE;
    switch (index) {
    case 0: engine->page = 0; break;
    case 1: engine->page = engine->pages / 4; break;
    case 2: engine->page = engine->pages / 2; break;
    default: engine->page = engine->pages - 1; break;
    }
    return EBOOK_OK;
}

ebook_result_t ebook_engine_get_location(const ebook_engine_t *engine,
                                         char *out, size_t capacity)
{
    if (!engine || !out || !capacity)
        return EBOOK_ERR_ARGUMENT;
    int n = snprintf(out, capacity, "mock:v1:%zu:%zu", engine->page, engine->pages);
    return n > 0 && (size_t)n < capacity ? EBOOK_OK : EBOOK_ERR_STATE;
}

ebook_result_t ebook_engine_go_to_location(ebook_engine_t *engine, const char *location,
                                           bool *clamped)
{
    if (!engine || !location)
        return EBOOK_ERR_ARGUMENT;
    unsigned long page = 0, pages = 0;
    char extra;
    if (sscanf(location, "mock:v1:%lu:%lu %c", &page, &pages, &extra) != 2 || !pages)
        return EBOOK_ERR_STATE;
    bool adjusted = pages != engine->pages || page >= engine->pages;
    if (page >= engine->pages)
        page = engine->pages - 1;
    engine->page = (size_t)page;
    if (clamped)
        *clamped = adjusted;
    return EBOOK_OK;
}

ebook_result_t ebook_engine_describe_current(const ebook_engine_t *engine,
                                             char *out, size_t capacity)
{
    if (!engine || !out || !capacity)
        return EBOOK_ERR_ARGUMENT;
    const char *chapter = "正文";
    if (engine->page == 0)
        chapter = "封面";
    else if (engine->page >= engine->pages * 3 / 4)
        chapter = "后记";
    snprintf(out, capacity, "%s · 第 %zu 页", chapter, engine->page + 1);
    return EBOOK_OK;
}
