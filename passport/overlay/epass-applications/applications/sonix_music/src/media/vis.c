#include "vis.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool luts_ready;
static int16_t hann_q15[VIS_FFT_N];
static int16_t tw_r_q15[VIS_FFT_N / 2];
static int16_t tw_i_q15[VIS_FFT_N / 2];
static uint16_t log2_lut_q12[65];
static int16_t polar_sin_q14[VIS_POLAR_BINS];
static int16_t polar_cos_q14[VIS_POLAR_BINS];
static int16_t sample_sin_q14[257];
static int16_t sample_cos_q14[257];
static uint8_t polar_gamma_lut[256];
static uint8_t sample_gamma_lut[256];
static uint16_t pal_polar[256];
static uint16_t pal_liss[256];
static uint16_t spec_fill_pal[256];

static uint16_t rgb565(uint8_t r, uint8_t g, uint8_t b)
{
    return (uint16_t)(((r & 0xF8u) << 8) | ((g & 0xFCu) << 3) | (b >> 3));
}

static uint16_t lerp565(uint8_t r1, uint8_t g1, uint8_t b1,
                        uint8_t r2, uint8_t g2, uint8_t b2, int num, int den)
{
    if (den <= 0)
        return rgb565(r1, g1, b1);
    if (num < 0)
        num = 0;
    else if (num > den)
        num = den;
    uint8_t r = (uint8_t)(r1 + ((r2 - r1) * num) / den);
    uint8_t g = (uint8_t)(g1 + ((g2 - g1) * num) / den);
    uint8_t b = (uint8_t)(b1 + ((b2 - b1) * num) / den);
    return rgb565(r, g, b);
}

static void init_vis_luts(void)
{
    if (luts_ready)
        return;
    for (int i = 0; i < VIS_FFT_N; ++i) {
        double w = 0.5 * (1.0 - cos(6.283185307179586 * (double)i / (double)(VIS_FFT_N - 1)));
        hann_q15[i] = (int16_t)llround(w * 32767.0);
    }
    for (int k = 0; k < VIS_FFT_N / 2; ++k) {
        double ang = -6.283185307179586 * (double)k / (double)VIS_FFT_N;
        tw_r_q15[k] = (int16_t)llround(cos(ang) * 32767.0);
        tw_i_q15[k] = (int16_t)llround(sin(ang) * 32767.0);
    }
    for (int i = 0; i <= 64; ++i)
        log2_lut_q12[i] = (uint16_t)llround(log2(1.0 + (double)i / 64.0) * 4096.0);

    for (int b = 0; b < VIS_POLAR_BINS; ++b) {
        double ang = -1.57079632679 + ((double)b / (double)(VIS_POLAR_BINS - 1)) * 3.14159265359;
        polar_sin_q14[b] = (int16_t)llround(sin(ang) * 16384.0);
        polar_cos_q14[b] = (int16_t)llround(cos(ang) * 16384.0);
    }
    for (int b = 0; b < 257; ++b) {
        double ang = -1.57079632679 + ((double)b / 256.0) * 3.14159265359;
        sample_sin_q14[b] = (int16_t)llround(sin(ang) * 16384.0);
        sample_cos_q14[b] = (int16_t)llround(cos(ang) * 16384.0);
    }

    for (int i = 0; i < 256; ++i) {
        double u = (double)i / 255.0;
        polar_gamma_lut[i] = (uint8_t)llround(pow(u, 0.55) * 235.0);
        sample_gamma_lut[i] = (uint8_t)llround(pow(u, 0.72) * 245.0);

        pal_polar[i] = lerp565(54, 178, 240, 200, 248, 255, i, 255);
        pal_liss[i] = lerp565(58, 186, 245, 205, 250, 255, i, 255);
        spec_fill_pal[i] = lerp565(22, 64, 118, 56, 138, 224, i, 255);
    }
    luts_ready = true;
}

static uint32_t isqrt32(uint32_t x)
{
    uint32_t r = 0, bit = 1u << 30;
    while (bit > x)
        bit >>= 2;
    while (bit) {
        if (x >= r + bit) {
            x -= r + bit;
            r = (r >> 1) + bit;
        } else {
            r >>= 1;
        }
        bit >>= 2;
    }
    return r;
}

static uint32_t isqrt64(uint64_t x)
{
    uint64_t r = 0, bit = (uint64_t)1 << 62;
    while (bit > x)
        bit >>= 2;
    while (bit) {
        if (x >= r + bit) {
            x -= r + bit;
            r = (r >> 1) + bit;
        } else {
            r >>= 1;
        }
        bit >>= 2;
    }
    return (uint32_t)r;
}

/* Returns 20*log10(v / 32768.0) in Q8 fixed-point (1/256 dB), max err < 0.16 dB */
static int32_t mag_q15_to_db_q8(uint32_t v)
{
    if (v == 0)
        return -120 * 256;
    int msb = 31 - __builtin_clz(v);
    uint32_t norm = (msb >= 14) ? (v >> (msb - 14)) : (v << (14 - msb));
    uint32_t frac = norm & 0x3FFFu;
    uint32_t idx = frac >> 8;
    uint32_t rem = frac & 0xFFu;
    int32_t l0 = log2_lut_q12[idx];
    int32_t l1 = log2_lut_q12[idx + 1];
    int32_t frac_log2_q12 = l0 + (((l1 - l0) * (int32_t)rem) >> 8);
    int32_t log2_q12 = ((msb - 15) << 12) + frac_log2_q12;
    return (int32_t)(((int64_t)log2_q12 * 1541) >> 12);
}

/* Fast integer atan2(s, m) * 2 clamped to [-pi/2 .. +pi/2], returned in Q14 radians [-25736 .. +25736] */
static int32_t fast_polar_ang_q14(int32_t s, int32_t m)
{
    int32_t abs_s = s < 0 ? -s : s;
    int32_t ang_q14;
    if (m >= abs_s) {
        /* 0 <= x <= 1 -> atan(x) ~= x * (0.97239 - 0.19195 * x^2) */
        int32_t x = (int32_t)(((int64_t)abs_s << 14) / (m > 0 ? m : 1));
        int32_t x2 = (x * x) >> 14;
        ang_q14 = (int32_t)(((int64_t)x * (15932 - ((3145 * x2) >> 14))) >> 14);
    } else {
        int32_t x = (int32_t)(((int64_t)m << 14) / (abs_s > 0 ? abs_s : 1));
        int32_t x2 = (x * x) >> 14;
        int32_t a = (int32_t)(((int64_t)x * (15932 - ((3145 * x2) >> 14))) >> 14);
        ang_q14 = 25736 - a; /* pi/2 - atan(m/abs_s) */
    }
    ang_q14 <<= 1; /* * 2.0f */
    if (ang_q14 > 25736)
        ang_q14 = 25736;
    return s < 0 ? -ang_q14 : ang_q14;
}

static inline uint16_t blend565_q5(uint16_t fg, uint16_t bg, uint32_t a5, uint32_t ia5)
{
    uint32_t rb = (((fg & 0xF81Fu) * a5 + (bg & 0xF81Fu) * ia5) >> 5) & 0xF81Fu;
    uint32_t g  = (((fg & 0x07E0u) * a5 + (bg & 0x07E0u) * ia5) >> 5) & 0x07E0u;
    return (uint16_t)(rb | g);
}

static inline uint16_t blend565(uint16_t fg, uint16_t bg, uint8_t a8)
{
    uint32_t a = ((uint32_t)a8 + 4u) >> 3;
    if (a == 0u)
        return bg;
    if (a >= 32u)
        return fg;
    return blend565_q5(fg, bg, a, 32u - a);
}

static inline void put_px(uint16_t *buf, int w, int h, int x, int y, uint16_t c, uint8_t a)
{
    if ((unsigned)x < (unsigned)w && (unsigned)y < (unsigned)h) {
        size_t idx = (size_t)y * (size_t)w + (size_t)x;
        buf[idx] = (a == 255u) ? c : blend565(c, buf[idx], a);
    }
}

static void hline(uint16_t *buf, int w, int h, int x0, int x1, int y, uint16_t c, uint8_t a)
{
    if ((unsigned)y >= (unsigned)h || a == 0u)
        return;
    if (x0 > x1) {
        int t = x0;
        x0 = x1;
        x1 = t;
    }
    if (x0 < 0)
        x0 = 0;
    if (x1 >= w)
        x1 = w - 1;
    size_t row_off = (size_t)y * (size_t)w;
    uint32_t a5 = ((uint32_t)a + 4u) >> 3;
    if (a5 == 0u)
        return;
    if (a5 >= 32u) {
        for (int x = x0; x <= x1; ++x)
            buf[row_off + (size_t)x] = c;
    } else {
        uint32_t ia5 = 32u - a5;
        for (int x = x0; x <= x1; ++x)
            buf[row_off + (size_t)x] = blend565_q5(c, buf[row_off + (size_t)x], a5, ia5);
    }
}

static void vline(uint16_t *buf, int w, int h, int x, int y0, int y1, uint16_t c, uint8_t a)
{
    if ((unsigned)x >= (unsigned)w || a == 0u)
        return;
    if (y0 > y1) {
        int t = y0;
        y0 = y1;
        y1 = t;
    }
    if (y0 < 0)
        y0 = 0;
    if (y1 >= h)
        y1 = h - 1;
    uint32_t a5 = ((uint32_t)a + 4u) >> 3;
    if (a5 == 0u)
        return;
    if (a5 >= 32u) {
        for (int y = y0; y <= y1; ++y)
            buf[(size_t)y * (size_t)w + (size_t)x] = c;
    } else {
        uint32_t ia5 = 32u - a5;
        for (int y = y0; y <= y1; ++y) {
            size_t idx = (size_t)y * (size_t)w + (size_t)x;
            buf[idx] = blend565_q5(c, buf[idx], a5, ia5);
        }
    }
}

static void draw_line_1px(uint16_t *buf, int w, int h, int x0, int y0, int x1, int y1, uint16_t c, uint8_t a)
{
    int dx = abs(x1 - x0);
    int sx = x0 < x1 ? 1 : -1;
    int dy = -abs(y1 - y0);
    int sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    for (;;) {
        put_px(buf, w, h, x0, y0, c, a);
        if (x0 == x1 && y0 == y1)
            break;
        int e2 = 2 * err;
        if (e2 >= dy) {
            err += dy;
            x0 += sx;
        }
        if (e2 <= dx) {
            err += dx;
            y0 += sy;
        }
    }
}

static void draw_line_2px(uint16_t *buf, int w, int h, int x0, int y0, int x1, int y1, uint16_t c, uint8_t a)
{
    int dx = abs(x1 - x0);
    int sx = x0 < x1 ? 1 : -1;
    int dy = -abs(y1 - y0);
    int sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    for (;;) {
        put_px(buf, w, h, x0, y0, c, a);
        put_px(buf, w, h, x0, y0 + 1, c, a);
        if (x0 == x1 && y0 == y1)
            break;
        int e2 = 2 * err;
        if (e2 >= dy) {
            err += dy;
            x0 += sx;
        }
        if (e2 <= dx) {
            err += dx;
            y0 += sy;
        }
    }
}

static void fill_triangle(uint16_t *buf, int w, int h,
                          int x0, int y0, int x1, int y1, int x2, int y2, uint16_t c, uint8_t a)
{
    if (y0 > y1) { int t = y0; y0 = y1; y1 = t; t = x0; x0 = x1; x1 = t; }
    if (y0 > y2) { int t = y0; y0 = y2; y2 = t; t = x0; x0 = x2; x2 = t; }
    if (y1 > y2) { int t = y1; y1 = y2; y2 = t; t = x1; x1 = x2; x2 = t; }
    if (y0 == y2)
        return;

    for (int y = y0; y <= y2; ++y) {
        int xa = x0 + ((x2 - x0) * (y - y0)) / (y2 - y0);
        int xb;
        if (y < y1)
            xb = (y1 != y0) ? (x0 + ((x1 - x0) * (y - y0)) / (y1 - y0)) : x1;
        else
            xb = (y2 != y1) ? (x1 + ((x2 - x1) * (y - y1)) / (y2 - y1)) : x2;
        hline(buf, w, h, xa, xb, y, c, a);
    }
}

/* Q21/Q15 hybrid 512-pt FFT: zero soft-float, max error 0.158 dB, RMS 0.043 dB */
static void fft_512_q15(const int16_t *in, uint32_t *mag_q15_out)
{
    int32_t re[VIS_FFT_N];
    int32_t im[VIS_FFT_N];
    for (int i = 0; i < VIS_FFT_N; ++i) {
        re[i] = ((int32_t)in[i] * (int32_t)hann_q15[i]) >> 9;
        im[i] = 0;
    }

    int j = 0;
    for (int i = 0; i < VIS_FFT_N; ++i) {
        if (i < j) {
            int32_t tr = re[i]; re[i] = re[j]; re[j] = tr;
            int32_t ti = im[i]; im[i] = im[j]; im[j] = ti;
        }
        int m = VIS_FFT_N >> 1;
        while (m >= 1 && j >= m) {
            j -= m;
            m >>= 1;
        }
        j += m;
    }

    for (int len = 2; len <= VIS_FFT_N; len <<= 1) {
        int half = len >> 1;
        int step = VIS_FFT_N / len;
        for (int i = 0; i < VIS_FFT_N; i += len) {
            for (int k = 0; k < half; ++k) {
                int tw = k * step;
                int32_t wr = tw_r_q15[tw];
                int32_t wi = tw_i_q15[tw];
                int idx0 = i + k, idx1 = idx0 + half;
                int32_t ur = re[idx0], ui = im[idx0];
                int32_t vr = (int32_t)(((int64_t)re[idx1] * wr - (int64_t)im[idx1] * wi) >> 15);
                int32_t vi = (int32_t)(((int64_t)re[idx1] * wi + (int64_t)im[idx1] * wr) >> 15);
                re[idx0] = ur + vr;
                im[idx0] = ui + vi;
                re[idx1] = ur - vr;
                im[idx1] = ui - vi;
            }
        }
    }

    for (int k = 0; k <= VIS_FFT_N / 2; ++k) {
        uint64_t p = (uint64_t)((int64_t)re[k] * re[k] + (int64_t)im[k] * im[k]);
        mag_q15_out[k] = (isqrt64(p) + 64u) >> 13;
    }
}

static void draw_tiny_char(uint16_t *buf, int w, int h, int x, int y, char ch, uint16_t c, uint8_t a)
{
    /* 3x5 pixel glyphs packed in 15 bits (row 0 = bits 14..12, ..., row 4 = bits 2..0) */
    uint16_t bits = 0;
    switch (ch) {
    case '0': bits = 0x7B6F; break;
    case '1': bits = 0x2497; break;
    case '2': bits = 0x73E7; break;
    case '3': bits = 0x72CF; break;
    case '4': bits = 0x5BC9; break;
    case '5': bits = 0x79CF; break;
    case '6': bits = 0x79EF; break;
    case '7': bits = 0x7249; break;
    case '8': bits = 0x7BEF; break;
    case '9': bits = 0x7BCF; break;
    case '-': bits = 0x01C0; break;
    case '+': bits = 0x05D0; break;
    case 'k': bits = 0x4BAD; break;
    case 'A': bits = 0x2BED; break;
    case 'C': bits = 0x7927; break;
    case 'E': bits = 0x79E7; break;
    case 'F': bits = 0x79E4; break;
    case 'I': bits = 0x7497; break;
    case 'J': bits = 0x124E; break;
    case 'L': bits = 0x4927; break;
    case 'M': bits = 0x5FED; break;
    case 'O': bits = 0x7B6F; break;
    case 'P': bits = 0x7BE4; break;
    case 'R': bits = 0x7BED; break;
    case 'S': bits = 0x79CF; break;
    case 'T': bits = 0x7492; break;
    case 'U': bits = 0x5B6F; break;
    case 'V': bits = 0x5B6A; break;
    case 'W': bits = 0x5BFA; break;
    default:  return;
    }
    for (int r = 0; r < 5; ++r) {
        for (int col = 0; col < 3; ++col) {
            if (bits & (1u << (14 - (r * 3 + col))))
                put_px(buf, w, h, x + col, y + r, c, a);
        }
    }
}

static void draw_tiny_str(uint16_t *buf, int w, int h, int x, int y, const char *s, uint16_t c, uint8_t a)
{
    for (; *s; ++s, x += 4)
        draw_tiny_char(buf, w, h, x, y, *s, c, a);
}

static void draw_tiny_centered(uint16_t *buf, int w, int h, int cx, int y, const char *s, uint16_t c, uint8_t a)
{
    int len = (int)strlen(s);
    int tw = len * 4 - 1;
    draw_tiny_str(buf, w, h, cx - tw / 2, y, s, c, a);
}

/* Public-domain 5x7 font matching imu_cube/epass_game, columns stored LSB-top. */
static const uint8_t vis_font5x7[96][5] = {
    {0,0,0,0,0},{0,0,95,0,0},{0,7,0,7,0},{20,127,20,127,20},
    {36,42,127,42,18},{35,19,8,100,98},{54,73,85,34,80},{0,5,3,0,0},
    {0,28,34,65,0},{0,65,34,28,0},{20,8,62,8,20},{8,8,62,8,8},
    {0,80,48,0,0},{8,8,8,8,8},{0,96,96,0,0},{32,16,8,4,2},
    {62,81,73,69,62},{0,66,127,64,0},{66,97,81,73,70},{33,65,69,75,49},
    {24,20,18,127,16},{39,69,69,69,57},{60,74,73,73,48},{1,113,9,5,3},
    {54,73,73,73,54},{6,73,73,41,30},{0,54,54,0,0},{0,86,54,0,0},
    {8,20,34,65,0},{20,20,20,20,20},{0,65,34,20,8},{2,1,81,9,6},
    {50,73,121,65,62},{126,17,17,17,126},{127,73,73,73,54},
    {62,65,65,65,34},{127,65,65,34,28},{127,73,73,73,65},
    {127,9,9,9,1},{62,65,73,73,122},{127,8,8,8,127},
    {0,65,127,65,0},{32,64,65,63,1},{127,8,20,34,65},
    {127,64,64,64,64},{127,2,12,2,127},{127,4,8,16,127},
    {62,65,65,65,62},{127,9,9,9,6},{62,65,81,33,94},
    {127,9,25,41,70},{70,73,73,73,49},{1,1,127,1,1},
    {63,64,64,64,63},{31,32,64,32,31},{63,64,56,64,63},
    {99,20,8,20,99},{3,4,120,4,3},{97,81,73,69,67},
    {0,127,65,65,0},{2,4,8,16,32},{0,65,65,127,0},{4,2,1,2,4},
    {64,64,64,64,64},{0,1,2,4,0},{32,84,84,84,120},
    {127,72,68,68,56},{56,68,68,68,32},{56,68,68,72,127},
    {56,84,84,84,24},{8,126,9,1,2},{12,82,82,82,62},
    {127,8,4,4,120},{0,68,125,64,0},{32,64,68,61,0},
    {127,16,40,68,0},{0,65,127,64,0},{124,4,24,4,120},
    {124,8,4,4,120},{56,68,68,68,56},{124,20,20,20,8},
    {8,20,20,24,124},{124,8,4,4,8},{72,84,84,84,32},
    {4,63,68,64,32},{60,64,64,32,124},{28,32,64,32,28},
    {60,64,48,64,60},{68,40,16,40,68},{12,80,80,80,60},
    {68,100,84,76,68},{0,8,54,65,0},{0,0,127,0,0},
    {0,65,54,8,0},{2,1,2,4,2},{127,127,127,127,127}
};

static void draw_font5x7_char(uint16_t *buf, int w, int h, int x, int y, char ch, uint16_t c, uint8_t a)
{
    unsigned char uc = (unsigned char)ch;
    if (uc < 0x20u || uc > 0x7fu)
        uc = '?';
    const uint8_t *cols = vis_font5x7[uc - 0x20u];
    for (int col = 0; col < 5; ++col) {
        uint8_t bits = cols[col];
        for (int row = 0; row < 7; ++row) {
            if (bits & (1u << row))
                put_px(buf, w, h, x + col, y + row, c, a);
        }
    }
}

static void draw_font5x7_right(uint16_t *buf, int w, int h, int right_x, int y,
                               const char *s, uint16_t c, uint8_t a)
{
    int len = (int)strlen(s);
    if (len <= 0)
        return;
    int x = right_x - (len * 6 - 1);
    for (int i = 0; i < len; ++i, x += 6)
        draw_font5x7_char(buf, w, h, x, y, s[i], c, a);
}

static void draw_vis_hud(sonix_vis_t *vis)
{
    int w = vis->px;
    int h = vis->px;
    if (w < 80 || h < 40)
        return;
    char fps_buf[24];
    char sync_buf[24];
    if (vis->hud_has_fps)
        snprintf(fps_buf, sizeof(fps_buf), "%u FPS", vis->hud_fps);
    else
        snprintf(fps_buf, sizeof(fps_buf), "-- FPS");
    int sync_ms = vis->hud_sync_ms < 0 ? 0 : vis->hud_sync_ms;
    snprintf(sync_buf, sizeof(sync_buf), "%dms SYNC", sync_ms);

    int right_x = w - 10;
    draw_font5x7_right(vis->pixels, w, h, right_x, h - 22, fps_buf, rgb565(175, 218, 255), 255);
    draw_font5x7_right(vis->pixels, w, h, right_x, h - 12, sync_buf, rgb565(138, 174, 214), 255);
}

static void cache_spec_bins(sonix_vis_t *vis, unsigned rate)
{
    if (vis->cached_rate == rate)
        return;
    vis->cached_rate = rate;
    double sr = rate > 0 ? (double)rate : 48000.0;
    double bin_hz = sr / (double)VIS_FFT_N;
    const double f0 = 350.0;
    const double f_min = 20.0;
    const double f_max = 20000.0;
    double log_min = log(f_min + f0);
    double log_span = log(f_max + f0) - log_min;

    for (int p = 0; p < VIS_SPEC_PTS; ++p) {
        double u = (double)p / (double)(VIS_SPEC_PTS - 1);
        double freq = exp(log_min + u * log_span) - f0;
        if (freq >= sr * 0.46) {
            vis->spec_b0[p] = 0;
            vis->spec_b1[p] = 0;
            vis->spec_frac_q8[p] = 0;
            vis->spec_tilt_q8[p] = -32000;
            continue;
        }
        double u_lo = (p > 0) ? ((double)p - 0.5) / (double)(VIS_SPEC_PTS - 1) : 0.0;
        double u_hi = (p + 1 < VIS_SPEC_PTS) ? ((double)p + 0.5) / (double)(VIS_SPEC_PTS - 1) : 1.0;
        double f_lo = exp(log_min + u_lo * log_span) - f0;
        double f_hi = exp(log_min + u_hi * log_span) - f0;
        int b_lo = (int)ceil(f_lo / bin_hz);
        int b_hi = (int)floor(f_hi / bin_hz);
        if (b_lo < 1) b_lo = 1;
        if (b_hi > VIS_FFT_N / 2) b_hi = VIS_FFT_N / 2;

        if (b_hi > b_lo) {
            vis->spec_b0[p] = (uint16_t)b_lo;
            vis->spec_b1[p] = (uint16_t)b_hi;
            vis->spec_frac_q8[p] = 0;
        } else {
            double fbin = freq / bin_hz;
            int b0 = (int)fbin;
            double frac = fbin - (double)b0;
            if (b0 < 1) {
                b0 = 1;
                frac = 0.0;
            }
            if (b0 >= VIS_FFT_N / 2) {
                b0 = VIS_FFT_N / 2 - 1;
                frac = 1.0;
            }
            vis->spec_b0[p] = (uint16_t)b0;
            vis->spec_b1[p] = (uint16_t)b0;
            vis->spec_frac_q8[p] = (uint8_t)llround(frac * 256.0);
        }
        double tilt_db = 4.5 * log2((freq > 20.0 ? freq : 20.0) / 1000.0);
        vis->spec_tilt_q8[p] = (int16_t)llround(tilt_db * 256.0);
    }
}

bool sonix_vis_init(sonix_vis_t *vis, int px)
{
    if (!vis || px <= 0)
        return false;
    init_vis_luts();
    if (vis->pixels && vis->bg_pixels && vis->vec_glow && vis->px == px)
        return true;
    free(vis->pixels);
    free(vis->bg_pixels);
    free(vis->vec_glow);
    memset(vis, 0, sizeof(*vis));
    size_t count = (size_t)px * (size_t)px;
    vis->pixels = calloc(count, sizeof(uint16_t));
    vis->bg_pixels = calloc(count, sizeof(uint16_t));
    vis->vec_glow = calloc(count, sizeof(uint8_t));
    if (!vis->pixels || !vis->bg_pixels || !vis->vec_glow) {
        free(vis->pixels);
        free(vis->bg_pixels);
        free(vis->vec_glow);
        vis->pixels = NULL;
        vis->bg_pixels = NULL;
        vis->vec_glow = NULL;
        return false;
    }
    vis->px = px;
    vis->dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    vis->dsc.header.cf = LV_COLOR_FORMAT_RGB565;
    vis->dsc.header.w = (uint32_t)px;
    vis->dsc.header.h = (uint32_t)px;
    vis->dsc.header.stride = (uint32_t)(px * 2);
    vis->dsc.data_size = (uint32_t)(count * sizeof(uint16_t));
    vis->dsc.data = (const uint8_t *)vis->pixels;
    return true;
}

void sonix_vis_free(sonix_vis_t *vis)
{
    if (!vis)
        return;
    free(vis->pixels);
    free(vis->bg_pixels);
    free(vis->vec_glow);
    memset(vis, 0, sizeof(*vis));
}

void sonix_vis_set_bg(sonix_vis_t *vis, const uint16_t *cover_pixels, bool enable)
{
    if (!vis || !vis->bg_pixels)
        return;
    if (!enable || !cover_pixels) {
        vis->has_bg = false;
        return;
    }
    size_t count = (size_t)vis->px * (size_t)vis->px;
    for (size_t i = 0; i < count; ++i)
        vis->bg_pixels[i] = (uint16_t)((cover_pixels[i] >> 1) & 0x7BEFu);
    vis->has_bg = true;
}

static void vis_clear_bg(sonix_vis_t *vis)
{
    size_t bytes = (size_t)vis->px * (size_t)vis->px * sizeof(uint16_t);
    if (vis->has_bg && vis->bg_pixels)
        memcpy(vis->pixels, vis->bg_pixels, bytes);
    else
        memset(vis->pixels, 0, bytes);
}

void sonix_vis_reset(sonix_vis_t *vis)
{
    if (!vis)
        return;
    memset(vis->spec_hist, 0, sizeof(vis->spec_hist));
    memset(vis->spec_fast, 0, sizeof(vis->spec_fast));
    memset(vis->spec_slow, 0, sizeof(vis->spec_slow));
    memset(vis->polar_fast, 0, sizeof(vis->polar_fast));
    memset(vis->polar_peak, 0, sizeof(vis->polar_peak));
    if (vis->vec_glow && vis->px > 0)
        memset(vis->vec_glow, 0, (size_t)vis->px * (size_t)vis->px);
    vis->vec_batch_len = 0;
    vis->corr_smooth = 0;
}

/* FabFilter Pro-Q 3 style spectrum analyzer (100% integer hot-path) */
static void render_spectrum(sonix_vis_t *vis, const int16_t *lr, unsigned frames, unsigned rate)
{
    int w = vis->px, h = vis->px;
    uint16_t *buf = vis->pixels;
    vis_clear_bg(vis);

    int x0 = 24, x1 = w - 12;
    int span = x1 - x0;
    int base_y = (h * 296) / 360;
    int top_y = (h * 64) / 360;
    int max_h = base_y - top_y;
    uint16_t c_grid = rgb565(90, 120, 160);
    uint16_t c_base = rgb565(120, 155, 200);
    uint16_t c_lbl_x = rgb565(175, 218, 255);
    uint16_t c_lbl_y = rgb565(242, 222, 168);

    /* Shifted-log grid lines for f0=350Hz over 20Hz..20kHz:
     * 0, 100, 200, 500, 1k, 2k, 3k, 5k, 10k, 15k, 20k */
    static const struct {
        int16_t pos_q10;
        const char *label;
    } spec_grid[] = {
        {   0, "0"   },
        {  50, NULL  }, /* 100 */
        { 101, "200" }, /* 200 */
        { 212, "500" }, /* 500 */
        { 331, "1k"  }, /* 1k */
        { 472, "2k"  }, /* 2k */
        { 564, NULL  }, /* 3k */
        { 683, "5k"  }, /* 5k */
        { 851, "10k" }, /* 10k */
        { 952, NULL  }, /* 15k */
        {1024, "20k" }, /* 20k */
    };
    static const char *const db_labels[5] = { "-72", "-54", "-36", "-18", "0" };

    for (int r = 1; r <= 4; ++r) {
        int gy = base_y - (max_h * r) / 4;
        hline(buf, w, h, x0, x1, gy, c_grid, 160);
    }
    for (size_t g = 0; g < sizeof(spec_grid) / sizeof(spec_grid[0]); ++g) {
        int gx = x0 + ((span * spec_grid[g].pos_q10) >> 10);
        vline(buf, w, h, gx, top_y, base_y, c_grid, 160);
        if (spec_grid[g].label) {
            int len = (int)strlen(spec_grid[g].label);
            int tw = len * 4 - 1;
            int lx = gx - tw / 2;
            if (lx < x0 - 1) lx = x0 - 1;
            if (lx + tw > x1) lx = x1 - tw;
            draw_tiny_str(buf, w, h, lx, top_y - 10, spec_grid[g].label, c_lbl_x, 255);
        }
    }
    hline(buf, w, h, x0, x1, base_y, c_base, 215);

    if (lr && frames > 0) {
        unsigned n = frames > VIS_FFT_N ? VIS_FFT_N : frames;
        const int16_t *src = lr + (frames - n) * 2u;
        if (n < VIS_FFT_N)
            memmove(vis->spec_hist, vis->spec_hist + n, (VIS_FFT_N - n) * sizeof(int16_t));
        for (unsigned i = 0; i < n; ++i)
            vis->spec_hist[VIS_FFT_N - n + i] = (int16_t)(((int32_t)src[2 * i] + (int32_t)src[2 * i + 1]) >> 1);
    }

    cache_spec_bins(vis, rate > 0 ? rate : 48000u);
    uint32_t mag[VIS_FFT_N / 2 + 1];
    fft_512_q15(vis->spec_hist, mag);

    for (int p = 0; p < VIS_SPEC_PTS; ++p) {
        int target = 0;
        if (lr && frames > 0 && vis->spec_b0[p] > 0) {
            uint16_t b0 = vis->spec_b0[p];
            uint16_t b1 = vis->spec_b1[p];
            uint32_t m;
            if (b1 > b0) {
                m = mag[b0];
                for (uint16_t k = b0 + 1; k <= b1; ++k) {
                    if (mag[k] > m)
                        m = mag[k];
                }
            } else {
                uint32_t frac = vis->spec_frac_q8[p];
                m = mag[b0] + (((int32_t)(mag[b0 + 1] - mag[b0]) * (int32_t)frac) >> 8);
            }
            int32_t db_q8 = mag_q15_to_db_q8(m) + vis->spec_tilt_q8[p];
            /* [-72 dB .. 0 dB] -> [0 .. max_h] */
            int32_t num = db_q8 + 72 * 256;
            if (num > 0) {
                target = (int)(((int64_t)num * max_h) / (72 * 256));
                if (target > max_h)
                    target = max_h;
            }
        }
        vis->spec_fast[p] = (vis->spec_fast[p] * 40 + target * 60) / 100;
        if (target >= vis->spec_slow[p])
            vis->spec_slow[p] = (vis->spec_slow[p] * 50 + target * 50) / 100;
        else
            vis->spec_slow[p] = (vis->spec_slow[p] * 92 + target * 8) / 100;
    }

    int fy_arr[VIS_SPEC_PTS];
    int sy_arr[VIS_SPEC_PTS];
    for (int p = 0; p < VIS_SPEC_PTS; ++p) {
        if (vis->spec_b1[p] > vis->spec_b0[p]) {
            fy_arr[p] = base_y - vis->spec_fast[p];
            sy_arr[p] = base_y - vis->spec_slow[p];
        } else {
            int pm = p > 0 ? p - 1 : p;
            int pp = p + 1 < VIS_SPEC_PTS ? p + 1 : p;
            int fv = (vis->spec_fast[pm] + vis->spec_fast[p] * 2 + vis->spec_fast[pp]) / 4;
            int sv = (vis->spec_slow[pm] + vis->spec_slow[p] * 2 + vis->spec_slow[pp]) / 4;
            fy_arr[p] = base_y - fv;
            sy_arr[p] = base_y - sv;
        }
    }

    uint16_t c_halo = rgb565(56, 108, 175);
    uint16_t c_slow_line = rgb565(120, 170, 228);
    uint16_t c_fast_line = rgb565(155, 215, 255);

    /* Precompute row-wise fill color & 5-bit alpha once per frame to eliminate per-pixel division */
    uint16_t row_pal[512];
    uint8_t row_a5[512];
    uint8_t row_ia5[512];
    int lut_h = base_y < 512 ? base_y : 512;
    int denom_h = max_h > 0 ? max_h : 1;
    for (int y = 0; y < lut_h; ++y) {
        int pidx = ((base_y - y) * 255) / denom_h;
        if (pidx > 255) pidx = 255;
        uint8_t fa = (uint8_t)(75 + (pidx * 75) / 255);
        uint32_t a5 = ((uint32_t)fa + 4u) >> 3;
        row_pal[y] = spec_fill_pal[pidx];
        row_a5[y] = (uint8_t)a5;
        row_ia5[y] = (uint8_t)(32u - a5);
    }
    const uint32_t halo_a5 = (85u + 4u) >> 3;
    const uint32_t halo_ia5 = 32u - halo_a5;

    int prev_x = x0;
    int prev_fy = fy_arr[0];
    int prev_sy = sy_arr[0];
    for (int p = 1; p < VIS_SPEC_PTS; ++p) {
        int px = x0 + (p * span) / (VIS_SPEC_PTS - 1);
        int fy = fy_arr[p];
        int sy = sy_arr[p];
        int seg = px > prev_x ? (px - prev_x) : 1;

        for (int x = prev_x; x <= px; ++x) {
            int t = x - prev_x;
            int y_fast = prev_fy + ((fy - prev_fy) * t) / seg;
            int y_slow = prev_sy + ((sy - prev_sy) * t) / seg;
            int yf_clamped = y_fast < 0 ? 0 : (y_fast > lut_h ? lut_h : y_fast);
            int ys_clamped = y_slow < 0 ? 0 : (y_slow > yf_clamped ? yf_clamped : y_slow);

            if ((unsigned)x < (unsigned)w) {
                size_t idx = (size_t)yf_clamped * (size_t)w + (size_t)x;
                for (int y = yf_clamped; y < lut_h; ++y, idx += (size_t)w)
                    buf[idx] = blend565_q5(row_pal[y], buf[idx], row_a5[y], row_ia5[y]);

                if (ys_clamped < yf_clamped) {
                    idx = (size_t)ys_clamped * (size_t)w + (size_t)x;
                    for (int y = ys_clamped; y < yf_clamped; ++y, idx += (size_t)w)
                        buf[idx] = blend565_q5(c_halo, buf[idx], halo_a5, halo_ia5);
                }
            }
        }
        draw_line_1px(buf, w, h, prev_x, prev_sy, px, sy, c_slow_line, 200);
        draw_line_1px(buf, w, h, prev_x, prev_fy, px, fy, c_fast_line, 255);
        prev_x = px;
        prev_fy = fy;
        prev_sy = sy;
    }

    for (int r = 0; r <= 4; ++r) {
        int gy = base_y - (max_h * r) / 4;
        int tw = (int)strlen(db_labels[r]) * 4 - 1;
        draw_tiny_str(buf, w, h, x0 - 4 - tw, gy - 2, db_labels[r], c_lbl_y, 255);
    }
    draw_tiny_centered(buf, w, h, w / 2, base_y + 14, "SPECTRUM", c_lbl_x, 255);
}

static void render_waveform(sonix_vis_t *vis, const int16_t *lr, unsigned frames)
{
    int w = vis->px, h = vis->px;
    uint16_t *buf = vis->pixels;
    vis_clear_bg(vis);

    int mid_y = h / 2;
    uint16_t c_grid = rgb565(90, 120, 160);
    uint16_t c_zero = rgb565(120, 155, 200);
    uint16_t c_wave = rgb565(136, 204, 255);
    uint16_t c_lbl_x = rgb565(175, 218, 255);
    uint16_t c_lbl_y = rgb565(242, 222, 168);

    for (int gx = 36; gx < w; gx += 36)
        vline(buf, w, h, gx, 36, h - 36, c_grid, 160);
    hline(buf, w, h, 22, w - 16, mid_y - h / 4, c_grid, 160);
    hline(buf, w, h, 22, w - 16, mid_y + h / 4, c_grid, 160);
    hline(buf, w, h, 22, w - 16, mid_y, c_zero, 215);
    draw_tiny_str(buf, w, h, 10, mid_y - h / 4 - 2, "+1", c_lbl_y, 255);
    draw_tiny_str(buf, w, h, 14, mid_y - 2, "0", c_lbl_y, 255);
    draw_tiny_str(buf, w, h, 10, mid_y + h / 4 - 2, "-1", c_lbl_y, 255);
    draw_tiny_centered(buf, w, h, w / 2, h - 22, "WAVEFORM", c_lbl_x, 255);

    if (!lr || frames < 4)
        return;

    unsigned trig = 0;
    for (unsigned i = 1; i < frames / 2; ++i) {
        int32_t s0 = ((int32_t)lr[2 * (i - 1)] + (int32_t)lr[2 * (i - 1) + 1]) >> 1;
        int32_t s1 = ((int32_t)lr[2 * i] + (int32_t)lr[2 * i + 1]) >> 1;
        if (s0 < 0 && s1 >= 0) {
            trig = i;
            break;
        }
    }
    unsigned avail = frames - trig;
    int x0 = 16, x1 = w - 17;
    int span = x1 - x0;
    int amp = (h * 115) / 360;

    int prev_x = x0, prev_y = mid_y;
    for (int x = x0; x <= x1; ++x) {
        unsigned idx = trig + ((unsigned)(x - x0) * (avail - 1)) / (unsigned)(span > 0 ? span : 1);
        int sm = ((int32_t)lr[2 * idx + 0] + (int32_t)lr[2 * idx + 1]) >> 1;
        int yw = mid_y - (sm * amp) / 32768;
        if (yw < 16) yw = 16; else if (yw >= h - 16) yw = h - 17;

        if (yw != mid_y) {
            int step = yw > mid_y ? 1 : -1;
            for (int y = mid_y + step; y != yw + step; y += step) {
                int dist = abs(y - mid_y);
                uint8_t r = (uint8_t)(24 + (36 * dist) / (amp > 0 ? amp : 1));
                uint8_t g = (uint8_t)(68 + (74 * dist) / (amp > 0 ? amp : 1));
                uint8_t b = (uint8_t)(124 + (98 * dist) / (amp > 0 ? amp : 1));
                uint8_t wa = (uint8_t)(75 + (75 * dist) / (amp > 0 ? amp : 1));
                put_px(buf, w, h, x, y, rgb565(r, g, b), wa);
            }
        }
        if (x > x0)
            draw_line_2px(buf, w, h, prev_x, prev_y, x, yw, c_wave, 255);
        prev_x = x;
        prev_y = yw;
    }
}

static void draw_polar_frame_and_corr(uint16_t *buf, int w, int h, int cx, int cy, int rad, int corr, const char *title)
{
    uint16_t c_arc = rgb565(115, 145, 185);
    uint16_t c_diag = rgb565(90, 120, 160);
    uint16_t c_lbl_x = rgb565(175, 218, 255);
    uint16_t c_lbl_y = rgb565(242, 222, 168);
    for (int b = 1; b < VIS_POLAR_BINS; ++b) {
        int x0 = cx + ((polar_sin_q14[b - 1] * rad) >> 14);
        int y0 = cy - ((polar_cos_q14[b - 1] * rad) >> 14);
        int x1 = cx + ((polar_sin_q14[b] * rad) >> 14);
        int y1 = cy - ((polar_cos_q14[b] * rad) >> 14);
        draw_line_1px(buf, w, h, x0, y0, x1, y1, c_arc, 215);
    }
    hline(buf, w, h, cx - rad, cx + rad, cy, c_arc, 215);
    vline(buf, w, h, cx, cy - rad, cy, c_diag, 160);
    int d = (rad * 181) >> 8;
    draw_line_1px(buf, w, h, cx, cy, cx - d, cy - d, c_diag, 160);
    draw_line_1px(buf, w, h, cx, cy, cx + d, cy - d, c_diag, 160);

    draw_tiny_str(buf, w, h, cx - rad - 7, cy - 2, "L", c_lbl_y, 255);
    draw_tiny_str(buf, w, h, cx + rad + 4, cy - 2, "R", c_lbl_y, 255);
    draw_tiny_centered(buf, w, h, cx, cy - rad - 8, "0", c_lbl_y, 255);
    draw_tiny_str(buf, w, h, cx - d - 13, cy - d - 6, "-45", c_lbl_y, 255);
    draw_tiny_str(buf, w, h, cx + d + 3, cy - d - 6, "+45", c_lbl_y, 255);

    int bar_x0 = cx - (w * 110) / 360;
    int bar_x1 = cx + (w * 110) / 360;
    int bar_y = (h * 296) / 360;
    hline(buf, w, h, bar_x0, bar_x1, bar_y, rgb565(95, 120, 155), 205);
    hline(buf, w, h, bar_x0, bar_x1, bar_y + 1, rgb565(95, 120, 155), 205);
    vline(buf, w, h, cx, bar_y - 4, bar_y + 5, rgb565(130, 160, 200), 235);
    int half_bar = (bar_x1 - bar_x0) / 2;
    int cx_ind = cx + (corr * half_bar) / 100;
    if (cx_ind < bar_x0) cx_ind = bar_x0;
    if (cx_ind > bar_x1) cx_ind = bar_x1;
    hline(buf, w, h, cx, cx_ind, bar_y, rgb565(72, 180, 242), 235);
    hline(buf, w, h, cx, cx_ind, bar_y + 1, rgb565(72, 180, 242), 235);
    for (int dy = -3; dy <= 4; ++dy)
        hline(buf, w, h, cx_ind - 1, cx_ind + 1, bar_y + dy, rgb565(235, 246, 255), 255);

    draw_tiny_str(buf, w, h, bar_x0 - 11, bar_y - 2, "-1", c_lbl_y, 255);
    draw_tiny_str(buf, w, h, bar_x1 + 4, bar_y - 2, "+1", c_lbl_y, 255);
    draw_tiny_centered(buf, w, h, cx, bar_y + 14, title, c_lbl_x, 255);
}

/* iZotope Ozone Imager Polar Level style (100% integer hot-path) */
static void render_polar(sonix_vis_t *vis, const int16_t *lr, unsigned frames)
{
    int w = vis->px, h = vis->px;
    uint16_t *buf = vis->pixels;
    vis_clear_bg(vis);

    int cx = w / 2;
    int cy = (h * 260) / 360;
    int rad = (w * 150) / 360;

    int bin_target[VIS_POLAR_BINS];
    memset(bin_target, 0, sizeof(bin_target));

    int corr_val = 0;
    if (lr && frames > 0) {
        uint64_t sum_ll = 0, sum_rr = 0;
        int64_t sum_lr = 0;
        unsigned step = frames > 512u ? 2u : 1u;
        for (unsigned i = 0; i < frames; i += step) {
            int32_t l = lr[2 * i + 0];
            int32_t r = lr[2 * i + 1];
            sum_ll += (uint64_t)((int64_t)l * l);
            sum_rr += (uint64_t)((int64_t)r * r);
            sum_lr += (int64_t)l * r;

            int32_t m = l + r;
            int32_t s = r - l;
            if (m < 0) {
                m = -m;
                s = -s;
            }
            uint32_t mag = isqrt32((uint32_t)(l * l + r * r));
            if (mag > 90u) {
                int32_t ang_q14 = fast_polar_ang_q14(s, m);
                int b = (int)(((int64_t)(ang_q14 + 25736) * (VIS_POLAR_BINS - 1) + 25736) / 51472);
                if (b < 0) b = 0;
                if (b >= VIS_POLAR_BINS) b = VIS_POLAR_BINS - 1;
                unsigned gidx = mag >> 7; /* 0..362 -> clamp 255 */
                if (gidx > 255u) gidx = 255u;
                int amp = (polar_gamma_lut[gidx] * rad) >> 8;
                if (amp > bin_target[b])
                    bin_target[b] = amp;
            }
        }
        uint64_t prod = (sum_ll >> 8) * (sum_rr >> 8);
        uint32_t denom = isqrt64(prod);
        if (denom > 0)
            corr_val = (int)((sum_lr >> 8) * 100 / (int64_t)denom);
        if (corr_val > 100) corr_val = 100;
        if (corr_val < -100) corr_val = -100;

        /* 2-pass 5-tap binomial angular smoothing [1, 4, 6, 4, 1]/16 for studio-smooth envelope */
        for (int pass = 0; pass < 2; ++pass) {
            int tmp[VIS_POLAR_BINS];
            for (int b = 0; b < VIS_POLAR_BINS; ++b) {
                int bm2 = b >= 2 ? bin_target[b - 2] : 0;
                int bm1 = b >= 1 ? bin_target[b - 1] : 0;
                int bp1 = b + 1 < VIS_POLAR_BINS ? bin_target[b + 1] : 0;
                int bp2 = b + 2 < VIS_POLAR_BINS ? bin_target[b + 2] : 0;
                tmp[b] = (bm2 + 4 * bm1 + 6 * bin_target[b] + 4 * bp1 + bp2 + 8) >> 4;
            }
            memcpy(bin_target, tmp, sizeof(bin_target));
        }
    }

    vis->corr_smooth = (vis->corr_smooth * 75 + corr_val * 25) / 100;
    for (int b = 0; b < VIS_POLAR_BINS; ++b) {
        int t = bin_target[b];
        if (t >= vis->polar_fast[b])
            vis->polar_fast[b] = (vis->polar_fast[b] * 45 + t * 55) / 100;
        else
            vis->polar_fast[b] = (vis->polar_fast[b] * 80 + t * 20) / 100;

        if (t >= vis->polar_peak[b])
            vis->polar_peak[b] = t;
        else
            vis->polar_peak[b] = (vis->polar_peak[b] * 94 + t * 6) / 100;
    }

    uint16_t c_peak_fill = rgb565(42, 104, 182);
    uint16_t c_peak_edge = rgb565(140, 210, 255);
    uint16_t c_fast_fill = rgb565(72, 178, 242);

    int prev_px = cx, prev_py = cy;
    for (int b = 0; b < VIS_POLAR_BINS; b += 2) {
        int pr = vis->polar_peak[b];
        int px = cx + ((polar_sin_q14[b] * pr) >> 14);
        int py = cy - ((polar_cos_q14[b] * pr) >> 14);
        if (b > 0)
            fill_triangle(buf, w, h, cx, cy, prev_px, prev_py, px, py, c_peak_fill, 85);
        prev_px = px;
        prev_py = py;
    }

    int prev_fx = cx, prev_fy = cy;
    for (int b = 0; b < VIS_POLAR_BINS; b += 2) {
        int fr = vis->polar_fast[b];
        int fx = cx + ((polar_sin_q14[b] * fr) >> 14);
        int fy = cy - ((polar_cos_q14[b] * fr) >> 14);
        if (b > 0)
            fill_triangle(buf, w, h, cx, cy, prev_fx, prev_fy, fx, fy, c_fast_fill, 150);
        prev_fx = fx;
        prev_fy = fy;
    }

    prev_px = cx;
    prev_py = cy;
    for (int b = 0; b < VIS_POLAR_BINS; b += 2) {
        int pr = vis->polar_peak[b];
        int px = cx + ((polar_sin_q14[b] * pr) >> 14);
        int py = cy - ((polar_cos_q14[b] * pr) >> 14);
        if (b > 0)
            draw_line_1px(buf, w, h, prev_px, prev_py, px, py, c_peak_edge, 255);
        prev_px = px;
        prev_py = py;
    }

    draw_polar_frame_and_corr(buf, w, h, cx, cy, rad, vis->corr_smooth, "POLAR LEVEL");
}

static void add_glow_px(uint8_t *glow, int w, int h, int x, int y, unsigned add)
{
    if ((unsigned)x >= (unsigned)w || (unsigned)y >= (unsigned)h)
        return;
    size_t idx = (size_t)y * (size_t)w + (size_t)x;
    unsigned v = (unsigned)glow[idx] + add;
    glow[idx] = (uint8_t)(v > 255u ? 255u : v);
}

static inline void add_glow_px_raw(uint8_t *glow, size_t idx, unsigned add)
{
    unsigned v = (unsigned)glow[idx] + add;
    glow[idx] = (uint8_t)(v > 255u ? 255u : v);
}

static void add_glow_dot(uint8_t *glow, int w, int h, int x, int y, unsigned center, unsigned edge)
{
    if ((unsigned)(x - 1) < (unsigned)(w - 2) && (unsigned)(y - 1) < (unsigned)(h - 2)) {
        size_t idx = (size_t)y * (size_t)w + (size_t)x;
        add_glow_px_raw(glow, idx, center);
        add_glow_px_raw(glow, idx - 1u, edge);
        add_glow_px_raw(glow, idx + 1u, edge);
        add_glow_px_raw(glow, idx - (size_t)w, edge);
        add_glow_px_raw(glow, idx + (size_t)w, edge);
        return;
    }
    add_glow_px(glow, w, h, x, y, center);
    add_glow_px(glow, w, h, x - 1, y, edge);
    add_glow_px(glow, w, h, x + 1, y, edge);
    add_glow_px(glow, w, h, x, y - 1, edge);
    add_glow_px(glow, w, h, x, y + 1, edge);
}

static void decay_glow_fast(uint8_t *glow, size_t total)
{
    /* Fast ~68.75% (176/256) phosphor retention per frame for crisp scatter decay */
    size_t i = 0;
    for (; i + 4 <= total; i += 4) {
        uint32_t v;
        memcpy(&v, glow + i, 4);
        if (v == 0)
            continue;
        glow[i + 0] = (uint8_t)(((unsigned)glow[i + 0] * 176u) >> 8);
        glow[i + 1] = (uint8_t)(((unsigned)glow[i + 1] * 176u) >> 8);
        glow[i + 2] = (uint8_t)(((unsigned)glow[i + 2] * 176u) >> 8);
        glow[i + 3] = (uint8_t)(((unsigned)glow[i + 3] * 176u) >> 8);
    }
    for (; i < total; ++i)
        glow[i] = (uint8_t)(((unsigned)glow[i] * 176u) >> 8);
}

static void blend_glow_range(uint16_t *buf, const uint8_t *glow, const uint16_t *pal,
                             size_t start_px, size_t count)
{
    size_t i = start_px;
    size_t end_px = start_px + count;
    for (; i + 4 <= end_px; i += 4) {
        uint32_t v;
        memcpy(&v, glow + i, 4);
        if (v == 0)
            continue;
        for (size_t k = 0; k < 4; ++k) {
            uint8_t g = glow[i + k];
            if (g)
                buf[i + k] = blend565(pal[g], buf[i + k], g);
        }
    }
    for (; i < end_px; ++i) {
        uint8_t g = glow[i];
        if (g)
            buf[i] = blend565(pal[g], buf[i], g);
    }
}

/* Ozone Imager Polar Sample style (scatter cloud + fast decay + correlation) */
static void render_polar_sample(sonix_vis_t *vis, const int16_t *lr, unsigned frames)
{
    int w = vis->px, h = vis->px;
    uint16_t *buf = vis->pixels;
    uint8_t *glow = vis->vec_glow;

    int cx = w / 2;
    int cy = (h * 260) / 360;
    int rad = (w * 150) / 360;
    int y_min = cy - rad - 1;
    int y_max = cy + 1;
    if (y_min < 0) y_min = 0;
    if (y_max >= h) y_max = h - 1;
    size_t start_px = (size_t)y_min * (size_t)w;
    size_t active_px = (size_t)(y_max - y_min + 1) * (size_t)w;

    vis_clear_bg(vis);
    decay_glow_fast(glow + start_px, active_px);

    int corr_val = 0;
    if (lr && frames > 0) {
        uint64_t sum_ll = 0, sum_rr = 0;
        int64_t sum_lr = 0;
        for (unsigned i = 0; i < frames; ++i) {
            int32_t l = lr[2 * i + 0];
            int32_t r = lr[2 * i + 1];
            sum_ll += (uint64_t)((int64_t)l * l);
            sum_rr += (uint64_t)((int64_t)r * r);
            sum_lr += (int64_t)l * r;

            int32_t m = l + r;
            int32_t s = r - l;
            if (m < 0) {
                m = -m;
                s = -s;
            }
            uint32_t mag = isqrt32((uint32_t)(l * l + r * r));
            if (mag > 65u) {
                int32_t ang_q14 = fast_polar_ang_q14(s, m);
                int b = (int)(((int64_t)(ang_q14 + 25736) * 256 + 25736) / 51472);
                if (b < 0) b = 0;
                if (b > 256) b = 256;
                unsigned gidx = (mag * 181u) >> 15;
                if (gidx > 255u) gidx = 255u;
                int rr = (sample_gamma_lut[gidx] * rad) >> 8;
                int px = cx + ((sample_sin_q14[b] * rr) >> 14);
                int py = cy - ((sample_cos_q14[b] * rr) >> 14);
                add_glow_dot(glow, w, h, px, py, 84, 18);
            }
        }
        uint64_t prod = (sum_ll >> 8) * (sum_rr >> 8);
        uint32_t denom = isqrt64(prod);
        if (denom > 0)
            corr_val = (int)((sum_lr >> 8) * 100 / (int64_t)denom);
        if (corr_val > 100) corr_val = 100;
        if (corr_val < -100) corr_val = -100;
    }
    vis->corr_smooth = (vis->corr_smooth * 75 + corr_val * 25) / 100;

    draw_polar_frame_and_corr(buf, w, h, cx, cy, rad, vis->corr_smooth, "POLAR SAMPLE");
    blend_glow_range(buf, glow, pal_polar, start_px, active_px);
}

/* Ozone Imager Lissajous diamond vectorscope (scatter cloud + fast alpha decay) */
static void render_lissajous(sonix_vis_t *vis, const int16_t *lr, unsigned frames)
{
    int w = vis->px, h = vis->px;
    uint16_t *buf = vis->pixels;
    uint8_t *glow = vis->vec_glow;

    int cx = w / 2;
    int cy = (h * 168) / 360;
    int rad = (w * 136) / 360;
    int y_min = cy - rad - 1;
    int y_max = cy + rad + 1;
    if (y_min < 0) y_min = 0;
    if (y_max >= h) y_max = h - 1;
    size_t start_px = (size_t)y_min * (size_t)w;
    size_t active_px = (size_t)(y_max - y_min + 1) * (size_t)w;

    vis_clear_bg(vis);
    decay_glow_fast(glow + start_px, active_px);

    if (lr && frames > 0) {
        for (unsigned i = 0; i < frames; ++i) {
            int l = lr[2 * i + 0];
            int r = lr[2 * i + 1];
            int px = cx + (((l - r) >> 1) * rad) / 32768;
            int py = cy - (((l + r) >> 1) * rad) / 32768;
            add_glow_dot(glow, w, h, px, py, 84, 18);
        }
    }

    uint16_t c_edge = rgb565(115, 145, 185);
    uint16_t c_axis = rgb565(90, 120, 160);
    uint16_t c_lbl_x = rgb565(175, 218, 255);
    uint16_t c_lbl_y = rgb565(242, 222, 168);
    vline(buf, w, h, cx, cy - rad, cy + rad, c_axis, 160);
    hline(buf, w, h, cx - rad, cx + rad, cy, c_axis, 160);
    draw_line_1px(buf, w, h, cx, cy - rad, cx + rad, cy, c_edge, 215);
    draw_line_1px(buf, w, h, cx + rad, cy, cx, cy + rad, c_edge, 215);
    draw_line_1px(buf, w, h, cx, cy + rad, cx - rad, cy, c_edge, 215);
    draw_line_1px(buf, w, h, cx - rad, cy, cx, cy - rad, c_edge, 215);

    draw_tiny_centered(buf, w, h, cx, cy - rad - 8, "+M", c_lbl_y, 255);
    draw_tiny_str(buf, w, h, cx - rad - 11, cy - 2, "-S", c_lbl_y, 255);
    draw_tiny_str(buf, w, h, cx + rad + 4, cy - 2, "+S", c_lbl_y, 255);
    draw_tiny_str(buf, w, h, cx - rad / 2 - 7, cy - rad / 2 - 7, "L", c_lbl_y, 255);
    draw_tiny_str(buf, w, h, cx + rad / 2 + 4, cy - rad / 2 - 7, "R", c_lbl_y, 255);
    draw_tiny_centered(buf, w, h, cx, cy + rad + 10, "LISSAJOUS", c_lbl_x, 255);

    blend_glow_range(buf, glow, pal_liss, start_px, active_px);
}

void sonix_vis_set_hud(sonix_vis_t *vis, unsigned fps, bool has_fps, int sync_ms)
{
    if (!vis)
        return;
    vis->hud_fps = fps;
    vis->hud_has_fps = has_fps;
    vis->hud_sync_ms = sync_ms;
}

void sonix_vis_render(sonix_vis_t *vis, sonix_vis_mode_t mode,
                      const int16_t *lr, unsigned frames, unsigned rate)
{
    if (!vis || !vis->pixels || mode == VIS_MODE_OFF)
        return;
    if (mode == VIS_MODE_SPECTRUM)
        render_spectrum(vis, lr, frames, rate);
    else if (mode == VIS_MODE_WAVEFORM)
        render_waveform(vis, lr, frames);
    else if (mode == VIS_MODE_POLAR_LEVEL)
        render_polar(vis, lr, frames);
    else if (mode == VIS_MODE_POLAR_SAMPLE)
        render_polar_sample(vis, lr, frames);
    else if (mode == VIS_MODE_LISSAJOUS)
        render_lissajous(vis, lr, frames);
    draw_vis_hud(vis);
}

const char *sonix_vis_mode_name(sonix_vis_mode_t mode)
{
    switch (mode) {
    case VIS_MODE_SPECTRUM:
        return "频谱";
    case VIS_MODE_WAVEFORM:
        return "波形";
    case VIS_MODE_POLAR_LEVEL:
        return "声场扇面";
    case VIS_MODE_POLAR_SAMPLE:
        return "声场星云";
    case VIS_MODE_LISSAJOUS:
        return "李萨如";
    default:
        return "关闭";
    }
}
