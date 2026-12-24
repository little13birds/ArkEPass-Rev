#include "ui_gfx.h"

#include <string.h>

static inline uint16_t argb_to_565(uint32_t argb)
{
    return (uint16_t)(((argb >> 8) & 0xf800u) | ((argb >> 5) & 0x07e0u) |
                      ((argb >> 3) & 0x001fu));
}

static inline void put_pixel(game_framebuffer_t *fb, int x, int y,
                             uint32_t argb)
{
    if (!fb || !fb->pixels || x < 0 || y < 0 || x >= fb->width ||
        y >= fb->height)
        return;
    uint8_t *row = (uint8_t *)fb->pixels + (size_t)y * fb->pitch;
    if (fb->format == GAME_PIXEL_FORMAT_RGB565)
        ((uint16_t *)row)[x] = argb_to_565(argb);
    else
        ((uint32_t *)row)[x] = argb;
}

void ui_gfx_fill(game_framebuffer_t *fb, int x, int y, int w, int h,
                 uint32_t argb)
{
    game_draw_rect_px(fb, x, y, w, h, argb);
}

static bool rounded_contains(int x, int y, int w, int h, int r)
{
    if (x < 0 || y < 0 || x >= w || y >= h)
        return false;
    if (r <= 0)
        return true;
    if (r > w / 2)
        r = w / 2;
    if (r > h / 2)
        r = h / 2;
    int dx = 0;
    int dy = 0;
    if (x < r)
        dx = 2 * (r - x) - 1;
    else if (x >= w - r)
        dx = 2 * (x - (w - r)) + 1;
    if (y < r)
        dy = 2 * (r - y) - 1;
    else if (y >= h - r)
        dy = 2 * (y - (h - r)) + 1;
    return dx * dx + dy * dy <= 4 * r * r;
}

static void rounded_raw(game_framebuffer_t *fb, int x, int y, int w, int h,
                        int r, uint32_t argb)
{
    if (!fb || w <= 0 || h <= 0)
        return;
    for (int py = 0; py < h; ++py) {
        int ay = y + py;
        if (ay < 0 || ay >= fb->height)
            continue;
        for (int px = 0; px < w; ++px) {
            if (!rounded_contains(px, py, w, h, r))
                continue;
            int ax = x + px;
            if (ax >= 0 && ax < fb->width)
                put_pixel(fb, ax, ay, argb);
        }
    }
}

void ui_gfx_round_rect(game_framebuffer_t *fb, int x, int y, int w, int h,
                       int radius, uint32_t fill, uint32_t border,
                       int border_width)
{
    if (!fb || w <= 0 || h <= 0)
        return;
    int bw = border_width > 0 ? border_width : 0;
    if (bw * 2 >= w || bw * 2 >= h)
        bw = 0;
    if (bw > 0) {
        rounded_raw(fb, x, y, w, h, radius, border);
        rounded_raw(fb, x + bw, y + bw, w - 2 * bw, h - 2 * bw,
                    radius > bw ? radius - bw : 0, fill);
    } else {
        rounded_raw(fb, x, y, w, h, radius, fill);
    }
}

void ui_gfx_circle(game_framebuffer_t *fb, int cx, int cy, int radius,
                   uint32_t fill, uint32_t border, int border_width)
{
    if (!fb || radius <= 0)
        return;
    int bw = border_width > 0 ? border_width : 0;
    if (bw >= radius)
        bw = 0;
    for (int dy = -radius; dy <= radius; ++dy) {
        for (int dx = -radius; dx <= radius; ++dx) {
            int d2 = dx * dx + dy * dy;
            uint32_t color;
            if (d2 > radius * radius)
                continue;
            if (bw > 0 && d2 > (radius - bw) * (radius - bw))
                color = border;
            else
                color = fill;
            put_pixel(fb, cx + dx, cy + dy, color);
        }
    }
}

int ui_text_width(const char *text, int scale)
{
    if (!text || scale <= 0 || !*text)
        return 0;
    size_t n = strlen(text);
    return (int)(n * 6 - 1) * scale;
}

void ui_text_center(game_framebuffer_t *fb, int cx, int y, const char *text,
                    int scale, uint32_t argb)
{
    if (!fb || !text)
        return;
    int x = cx - ui_text_width(text, scale) / 2;
    game_draw_text(fb, x, y, text, scale, argb);
}

void ui_text_fit(char *dst, size_t dst_size, const char *src,
                 size_t max_chars)
{
    if (!dst || !dst_size)
        return;
    dst[0] = '\0';
    if (!src || !max_chars)
        return;
    if (max_chars >= dst_size)
        max_chars = dst_size - 1;

    size_t src_len = strlen(src);
    size_t keep = src_len;
    size_t dots = 0;
    if (keep > max_chars) {
        dots = max_chars < 3 ? max_chars : 3;
        keep = max_chars - dots;
    }
    size_t out = 0;
    for (size_t i = 0; i < keep && out + 1 < dst_size; ++i) {
        unsigned char c = (unsigned char)src[i];
        if (c < 32 || c > 126)
            c = '?';
        dst[out++] = (char)c;
    }
    for (size_t i = 0; i < dots && out + 1 < dst_size; ++i)
            dst[out++] = '.';
    dst[out] = '\0';
}
