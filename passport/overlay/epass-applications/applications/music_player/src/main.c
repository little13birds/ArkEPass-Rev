#define _POSIX_C_SOURCE 200809L
#include "audio.h"
#include "debug.h"
#include "hal_run.h"
#include "library.h"
#include "platform.h"

#include <ctype.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#ifndef FONT_BODY_PATH
#define FONT_BODY_PATH "/usr/share/fonts/epass/SourceHanSansSC-Regular.otf"
#endif
#ifndef FONT_TITLE_PATH
#define FONT_TITLE_PATH "/usr/share/fonts/epass/SourceHanSerifSC-Heavy.otf"
#endif
#ifndef FONT_DISPLAY_PATH
#define FONT_DISPLAY_PATH "/usr/share/fonts/epass/BebasNeue.otf"
#endif
#ifndef FONT_ICON_PATH
#define FONT_ICON_PATH "/usr/share/fonts/epass/Font-Awesome-7-Free-Solid-900.otf"
#endif

#define FA_MUSIC    "\xef\x80\x81"
#define FA_VOL_MUTE "\xef\x80\xa6"
#define FA_VOL_UP   "\xef\x80\xa8"
#define FA_PLAY     "\xef\x81\x8b"
#define FA_PAUSE    "\xef\x81\x8c"
#define FA_CHEVRON  "\xef\x81\x93"

enum {
    ROWS = 5,
    INITIAL_VOLUME = 10,
    KEY3_LONG_MS = 380,
    DEBUG_REFRESH_MS = 250,
};

static volatile sig_atomic_t stopping;

typedef struct {
    lv_obj_t *card, *div, *title, *sub, *badge;
} lib_row_ui_t;

typedef struct {
    lv_obj_t *bar, *k12, *t12, *k3, *t3, *k4, *t4;
} nav_bar_ui_t;

typedef struct {
    iv_platform_t platform;
    void *partial_buf;
    music_library_t library;
    music_audio_t audio;

    lv_font_t *font_title, *font_body, *font_sub, *font_num, *font_badge, *font_icon;

    lv_obj_t *lib_view, *lib_heading, *lib_meta, *lib_empty, *lib_hint;
    lib_row_ui_t rows[ROWS];
    lv_obj_t *mini_card, *mini_icon, *mini_title, *mini_time;
    nav_bar_ui_t lib_nav;

    lv_obj_t *pb_view, *pb_back, *pb_badge, *pb_hero;
    lv_obj_t *pb_track_idx, *pb_title, *pb_artist, *pb_subtitle;
    lv_obj_t *pb_progress, *pb_knob, *pb_time_cur, *pb_time_tot;
    lv_obj_t *pb_status_box, *pb_status_icon, *pb_status_text, *pb_status_meta;
    lv_obj_t *pb_vol_box, *pb_vol_icon, *pb_vol_bar, *pb_vol_pct;
    nav_bar_ui_t pb_nav;

    lv_obj_t *debug_panel, *debug_title, *debug_body, *debug_footer;

    int codec_card;
    unsigned shown_track, shown_bits, shown_lib_bits, shown_volume;
    unsigned shown_elapsed, shown_duration;
    int shown_state;
    bool shown_tone;
    size_t shown_lib_sel, shown_lib_page;
    bool shown_mini_visible;
    int shown_mini_state;
    unsigned shown_mini_track, shown_mini_elapsed, shown_mini_dur;

    unsigned debug_page;
    uint32_t key3_down_ms, debug_last_ms;
    bool playing, chinese, debug_open, key3_down, key3_long_fired;
} music_app_t;

static int sx(const music_app_t *app, int v)
{
    return v * app->platform.width / 360;
}

static int sy(const music_app_t *app, int v)
{
    return v * app->platform.height / 640;
}

static const char *tr(const music_app_t *app, const char *zh, const char *en)
{
    return app->chinese ? zh : en;
}

static void stop_signal(int signal_number)
{
    (void)signal_number;
    stopping = 1;
}

static uint32_t monotonic_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)((uint64_t)ts.tv_sec * 1000u + (uint64_t)(ts.tv_nsec / 1000000u));
}

static lv_font_t *load_font(const char *path, int px)
{
    if (!path || px <= 0)
        return NULL;
    return lv_freetype_font_create(path, LV_FREETYPE_FONT_RENDER_MODE_BITMAP,
                                   (uint32_t)px, LV_FREETYPE_FONT_STYLE_NORMAL);
}

static const lv_font_t *pick_font(const music_app_t *app, const lv_font_t *primary)
{
    return primary ? primary : app->font_body;
}

static lv_obj_t *make_label(lv_obj_t *parent, const lv_font_t *font, uint32_t color,
                            int x, int y, int w, int h)
{
    lv_obj_t *obj = lv_label_create(parent);
    lv_obj_set_pos(obj, x, y);
    lv_obj_set_size(obj, w, h);
    lv_label_set_long_mode(obj, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_color(obj, lv_color_hex(color), 0);
    if (font)
        lv_obj_set_style_text_font(obj, font, 0);
    return obj;
}

static lv_obj_t *make_box(lv_obj_t *parent, int x, int y, int w, int h, int radius,
                          uint32_t bg, uint32_t border, int border_w)
{
    lv_obj_t *obj = lv_obj_create(parent);
    lv_obj_set_pos(obj, x, y);
    lv_obj_set_size(obj, w, h);
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_pad_all(obj, 0, 0);
    lv_obj_set_style_radius(obj, radius, 0);
    lv_obj_set_style_bg_color(obj, lv_color_hex(bg), 0);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(obj, border_w, 0);
    lv_obj_set_style_border_color(obj, lv_color_hex(border), 0);
    return obj;
}

static void make_key_slot(const music_app_t *app, lv_obj_t *bar, int x, int kw,
                          const char *key_txt, bool accent, lv_obj_t **pill_out,
                          lv_obj_t **txt_out)
{
    lv_obj_t *pill = make_box(bar, sx(app, x), sy(app, 12), sx(app, kw), sy(app, 30),
                              sx(app, 7), accent ? 0x3ec5f0 : 0x182531,
                              accent ? 0x3ec5f0 : 0x2c4052, 1);
    lv_obj_t *kl = lv_label_create(pill);
    lv_label_set_text(kl, key_txt);
    lv_obj_set_style_text_color(kl, lv_color_hex(accent ? 0x071219 : 0xb4cadc), 0);
    if (pick_font(app, app->font_badge))
        lv_obj_set_style_text_font(kl, pick_font(app, app->font_badge), 0);
    lv_obj_center(kl);

    lv_obj_t *tl = make_label(bar, app->font_sub, accent ? 0xf2f8fc : 0x9ab0c2,
                              sx(app, x + kw + 8), sy(app, 15), sx(app, 62), sy(app, 24));
    *pill_out = pill;
    *txt_out = tl;
}

static void init_nav_bar(const music_app_t *app, lv_obj_t *parent, int y, nav_bar_ui_t *nav)
{
    nav->bar = make_box(parent, sx(app, 16), sy(app, y), sx(app, 328), sy(app, 54),
                        sx(app, 12), 0x0f171f, 0x243444, 1);
    make_key_slot(app, nav->bar, 10, 38, "1/2", false, &nav->k12, &nav->t12);
    make_key_slot(app, nav->bar, 116, 34, "3", true, &nav->k3, &nav->t3);
    make_key_slot(app, nav->bar, 222, 34, "4", false, &nav->k4, &nav->t4);
}

static void sanitize_text(const char *src, char *dst, size_t dst_sz)
{
    snprintf(dst, dst_sz, "%s", src);
    for (char *p = dst; *p; ++p) {
        if ((unsigned char)*p < 32)
            *p = ' ';
    }
}

static void set_title_text(lv_obj_t *obj, const char *text)
{
    char clean[320];
    sanitize_text(text, clean, sizeof(clean));
    lv_label_set_long_mode(obj, LV_LABEL_LONG_DOT);
    lv_label_set_text(obj, clean);
}

static void set_hero_title(music_app_t *app, const char *text)
{
    char clean[320];
    sanitize_text(text, clean, sizeof(clean));
    lv_label_set_long_mode(app->pb_title, LV_LABEL_LONG_DOT);
    lv_label_set_text(app->pb_title, clean);
}

static void parse_track_meta(const char *path, char *title, size_t title_sz,
                             char *artist, size_t artist_sz, char *ext_out, size_t ext_sz)
{
    const char *base = music_basename(path);
    char stem[256];
    snprintf(stem, sizeof(stem), "%s", base);
    char *dot = strrchr(stem, '.');
    if (dot && dot != stem) {
        size_t i = 0;
        for (const char *s = dot + 1; *s && i + 1 < ext_sz; ++s)
            ext_out[i++] = (char)toupper((unsigned char)*s);
        ext_out[i] = '\0';
        *dot = '\0';
    } else {
        snprintf(ext_out, ext_sz, "PCM");
    }

    const char *sep = strstr(stem, " - ");
    if (sep && sep > stem && sep[3] != '\0') {
        size_t alen = (size_t)(sep - stem);
        if (alen >= artist_sz)
            alen = artist_sz - 1;
        memcpy(artist, stem, alen);
        artist[alen] = '\0';
        snprintf(title, title_sz, "%s", sep + 3);
    } else {
        artist[0] = '\0';
        snprintf(title, title_sz, "%s", stem);
    }
}

static void format_mmss(unsigned sec, char *out, size_t out_sz)
{
    snprintf(out, out_sz, "%02u:%02u", sec / 60u, sec % 60u);
}

static void update_knob_ms(music_app_t *app, unsigned elapsed_ms, unsigned duration_ms)
{
    int bx = sx(app, 18);
    int bw = sx(app, 324);
    int by = sy(app, 348);
    int bh = sy(app, 8);
    int kw = sx(app, 16);
    if (duration_ms == 0) {
        lv_obj_add_flag(app->pb_knob, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    lv_obj_clear_flag(app->pb_knob, LV_OBJ_FLAG_HIDDEN);
    if (elapsed_ms > duration_ms)
        elapsed_ms = duration_ms;
    int px = bx + (int)((uint64_t)bw * elapsed_ms / duration_ms) - kw / 2;
    if (px < bx)
        px = bx;
    if (px > bx + bw - kw)
        px = bx + bw - kw;
    lv_obj_set_pos(app->pb_knob, px, by + (bh - kw) / 2);
}

static void init_library_ui(music_app_t *app)
{
    int w = app->platform.width, h = app->platform.height;
    app->lib_view = lv_obj_create(lv_screen_active());
    lv_obj_set_pos(app->lib_view, 0, 0);
    lv_obj_set_size(app->lib_view, w, h);
    lv_obj_clear_flag(app->lib_view, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_pad_all(app->lib_view, 0, 0);
    lv_obj_set_style_border_width(app->lib_view, 0, 0);
    lv_obj_set_style_bg_opa(app->lib_view, LV_OPA_TRANSP, 0);

    app->lib_heading = make_label(app->lib_view, pick_font(app, app->font_title), 0xf2f8fc,
                                  sx(app, 18), sy(app, 18), sx(app, 324), sy(app, 38));
    lv_label_set_text(app->lib_heading, tr(app, "我的音乐", "MY MUSIC"));

    app->lib_meta = make_label(app->lib_view, app->font_sub, 0x8ea8be,
                               sx(app, 18), sy(app, 58), sx(app, 324), sy(app, 24));

    for (unsigned i = 0; i < ROWS; ++i) {
        int ry = sy(app, 92 + (int)i * 74);
        lib_row_ui_t *r = &app->rows[i];
        r->card = make_box(app->lib_view, sx(app, 16), ry, sx(app, 328), sy(app, 68),
                           sx(app, 12), 0x162532, 0x3ec5f0, 0);
        lv_obj_set_style_bg_opa(r->card, LV_OPA_TRANSP, 0);

        r->title = make_label(r->card, app->font_body, 0xd2deea,
                              sx(app, 12), sy(app, 9), sx(app, 242), sy(app, 26));

        r->sub = make_label(r->card, app->font_sub, 0x8ea8be,
                            sx(app, 12), sy(app, 37), sx(app, 242), sy(app, 22));

        r->badge = make_box(r->card, sx(app, 262), sy(app, 20), sx(app, 54), sy(app, 28),
                            sx(app, 7), 0x16222c, 0x2e4254, 1);
        lv_obj_t *bl = lv_label_create(r->badge);
        lv_obj_set_style_text_color(bl, lv_color_hex(0x96b0c6), 0);
        if (pick_font(app, app->font_badge))
            lv_obj_set_style_text_font(bl, pick_font(app, app->font_badge), 0);
        lv_obj_center(bl);

        r->div = make_box(app->lib_view, sx(app, 24), ry + sy(app, 71), sx(app, 312), 1,
                          0, 0x1b2935, 0x1b2935, 0);
    }

    app->lib_empty = make_label(app->lib_view, app->font_body, 0x8ea8be,
                                sx(app, 24), sy(app, 240), sx(app, 312), sy(app, 70));
    lv_label_set_long_mode(app->lib_empty, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(app->lib_empty, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(app->lib_empty, tr(app, "请把歌曲放入 SD 卡 /sd/music 目录",
                                         "Put audio files in /sd/music"));
    lv_obj_add_flag(app->lib_empty, LV_OBJ_FLAG_HIDDEN);

    app->mini_card = make_box(app->lib_view, sx(app, 16), sy(app, 480), sx(app, 328), sy(app, 70),
                              sx(app, 12), 0x111c26, 0x243444, 1);
    app->mini_icon = make_label(app->mini_card, pick_font(app, app->font_icon), 0x3ec5f0,
                                sx(app, 14), sy(app, 24), sx(app, 24), sy(app, 24));
    app->mini_title = make_label(app->mini_card, app->font_body, 0xf2f8fc,
                                 sx(app, 44), sy(app, 10), sx(app, 270), sy(app, 26));
    app->mini_time = make_label(app->mini_card, pick_font(app, app->font_badge), 0x3ec5f0,
                                sx(app, 44), sy(app, 39), sx(app, 200), sy(app, 22));
    lv_obj_add_flag(app->mini_card, LV_OBJ_FLAG_HIDDEN);

    app->lib_hint = make_label(app->lib_view, app->font_sub, 0x728a9e,
                               sx(app, 16), sy(app, 506), sx(app, 328), sy(app, 26));
    lv_obj_set_style_text_align(app->lib_hint, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(app->lib_hint, tr(app, "长按 3 键查看音频与硬件调试状态",
                                        "Hold 3 for audio & register debug"));

    init_nav_bar(app, app->lib_view, 566, &app->lib_nav);
    lv_label_set_text(app->lib_nav.t12, tr(app, "选曲", "Browse"));
    lv_label_set_text(app->lib_nav.t3, tr(app, "播放", "Play"));
    lv_label_set_text(app->lib_nav.t4, tr(app, "退出", "Exit"));
}

static void init_playback_ui(music_app_t *app)
{
    int w = app->platform.width, h = app->platform.height;
    app->pb_view = lv_obj_create(lv_screen_active());
    lv_obj_set_pos(app->pb_view, 0, 0);
    lv_obj_set_size(app->pb_view, w, h);
    lv_obj_clear_flag(app->pb_view, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_pad_all(app->pb_view, 0, 0);
    lv_obj_set_style_border_width(app->pb_view, 0, 0);
    lv_obj_set_style_bg_opa(app->pb_view, LV_OPA_TRANSP, 0);

    app->pb_back = make_label(app->pb_view, app->font_sub, 0x8ea8be,
                              sx(app, 18), sy(app, 21), sx(app, 120), sy(app, 26));
    if (app->font_icon) {
        lv_obj_t *chev = make_label(app->pb_view, app->font_icon, 0x8ea8be,
                                    sx(app, 18), sy(app, 22), sx(app, 18), sy(app, 22));
        lv_label_set_text(chev, FA_CHEVRON);
        lv_obj_set_x(app->pb_back, sx(app, 38));
    }
    lv_label_set_text(app->pb_back, tr(app, "曲库", "Library"));

    app->pb_badge = make_box(app->pb_view, sx(app, 194), sy(app, 18), sx(app, 150), sy(app, 30),
                             sx(app, 15), 0x111c26, 0x243444, 1);
    lv_obj_t *bl = lv_label_create(app->pb_badge);
    lv_obj_set_style_text_color(bl, lv_color_hex(0x9adbf5), 0);
    if (pick_font(app, app->font_badge))
        lv_obj_set_style_text_font(bl, pick_font(app, app->font_badge), 0);
    lv_obj_center(bl);

    /* HERO CARD: Song Title as Main Focal Section + Artist & Format underneath */
    app->pb_hero = make_box(app->pb_view, sx(app, 16), sy(app, 64), sx(app, 328), sy(app, 260),
                            sx(app, 16), 0x111c26, 0x243444, 1);
    make_box(app->pb_hero, sx(app, 16), sy(app, 16), sx(app, 42), sy(app, 4),
             sx(app, 2), 0x3ec5f0, 0x3ec5f0, 0);
    app->pb_track_idx = make_label(app->pb_hero, pick_font(app, app->font_badge), 0x3ec5f0,
                                   sx(app, 68), sy(app, 9), sx(app, 180), sy(app, 24));

    app->pb_title = make_label(app->pb_hero, pick_font(app, app->font_title), 0xf2f8fc,
                               sx(app, 16), sy(app, 42), sx(app, 296), sy(app, 98));
    lv_obj_set_style_text_line_space(app->pb_title, sy(app, 4), 0);

    make_box(app->pb_hero, sx(app, 16), sy(app, 152), sx(app, 296), 1,
             0, 0x1b2935, 0x1b2935, 0);

    app->pb_artist = make_label(app->pb_hero, app->font_body, 0x9adbf5,
                                sx(app, 16), sy(app, 168), sx(app, 296), sy(app, 28));
    app->pb_subtitle = make_label(app->pb_hero, app->font_sub, 0x8ea8be,
                                  sx(app, 16), sy(app, 202), sx(app, 296), sy(app, 26));

    /* Smooth millisecond timeline */
    app->pb_progress = lv_bar_create(app->pb_view);
    lv_obj_set_pos(app->pb_progress, sx(app, 18), sy(app, 348));
    lv_obj_set_size(app->pb_progress, sx(app, 324), sy(app, 8));
    lv_obj_set_style_radius(app->pb_progress, 4, LV_PART_MAIN);
    lv_obj_set_style_radius(app->pb_progress, 4, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(app->pb_progress, lv_color_hex(0x1e2d3b), LV_PART_MAIN);
    lv_obj_set_style_bg_color(app->pb_progress, lv_color_hex(0x3ec5f0), LV_PART_INDICATOR);

    int kw = sx(app, 16);
    app->pb_knob = make_box(app->pb_view, sx(app, 18), sy(app, 344), kw, kw,
                            LV_RADIUS_CIRCLE, 0xf2f8fc, 0xf2f8fc, 0);

    app->pb_time_cur = make_label(app->pb_view, pick_font(app, app->font_num), 0xf2f8fc,
                                  sx(app, 18), sy(app, 370), sx(app, 100), sy(app, 30));
    app->pb_time_tot = make_label(app->pb_view, pick_font(app, app->font_num), 0x8ea8be,
                                  sx(app, 242), sy(app, 370), sx(app, 100), sy(app, 30));
    lv_obj_set_style_text_align(app->pb_time_tot, LV_TEXT_ALIGN_RIGHT, 0);

    app->pb_status_box = make_box(app->pb_view, sx(app, 16), sy(app, 424), sx(app, 328), sy(app, 52),
                                  sx(app, 12), 0x111c26, 0x243444, 1);
    app->pb_status_icon = make_label(app->pb_status_box, pick_font(app, app->font_icon), 0x3ec5f0,
                                     sx(app, 16), sy(app, 16), sx(app, 22), sy(app, 22));
    app->pb_status_text = make_label(app->pb_status_box, app->font_body, 0xf2f8fc,
                                     sx(app, 44), sy(app, 13), sx(app, 160), sy(app, 26));
    app->pb_status_meta = make_label(app->pb_status_box, app->font_sub, 0x8ea8be,
                                     sx(app, 204), sy(app, 15), sx(app, 108), sy(app, 24));
    lv_obj_set_style_text_align(app->pb_status_meta, LV_TEXT_ALIGN_RIGHT, 0);
    lv_label_set_text(app->pb_status_meta, tr(app, "长按3 调试", "Hold 3 Debug"));

    app->pb_vol_box = make_box(app->pb_view, sx(app, 16), sy(app, 490), sx(app, 328), sy(app, 52),
                               sx(app, 12), 0x111c26, 0x243444, 1);
    app->pb_vol_icon = make_label(app->pb_vol_box, pick_font(app, app->font_icon), 0x8ea8be,
                                  sx(app, 16), sy(app, 16), sx(app, 24), sy(app, 22));
    app->pb_vol_bar = lv_bar_create(app->pb_vol_box);
    lv_obj_set_pos(app->pb_vol_bar, sx(app, 48), sy(app, 22));
    lv_obj_set_size(app->pb_vol_bar, sx(app, 202), sy(app, 8));
    lv_obj_set_style_radius(app->pb_vol_bar, 4, LV_PART_MAIN);
    lv_obj_set_style_radius(app->pb_vol_bar, 4, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(app->pb_vol_bar, lv_color_hex(0x1e2d3b), LV_PART_MAIN);
    lv_obj_set_style_bg_color(app->pb_vol_bar, lv_color_hex(0x3ec5f0), LV_PART_INDICATOR);
    app->pb_vol_pct = make_label(app->pb_vol_box, pick_font(app, app->font_num), 0xf2f8fc,
                                 sx(app, 256), sy(app, 13), sx(app, 56), sy(app, 28));
    lv_obj_set_style_text_align(app->pb_vol_pct, LV_TEXT_ALIGN_RIGHT, 0);

    init_nav_bar(app, app->pb_view, 566, &app->pb_nav);
    lv_label_set_text(app->pb_nav.t12, tr(app, "音量", "Vol"));
    lv_label_set_text(app->pb_nav.t3, tr(app, "暂停", "Pause"));
    lv_label_set_text(app->pb_nav.t4, tr(app, "曲库", "List"));
    lv_obj_add_flag(app->pb_view, LV_OBJ_FLAG_HIDDEN);
}

static void init_debug_ui(music_app_t *app)
{
    int w = app->platform.width, h = app->platform.height;
    app->debug_panel = make_box(lv_screen_active(), w * 10 / 360, h * 14 / 640,
                                w * 340 / 360, h * 612 / 640, 8, 0x0c1722, 0x4ea8c7, 1);
    lv_obj_set_style_pad_all(app->debug_panel, 10, 0);

    app->debug_title = make_label(app->debug_panel, app->font_sub, 0x79d8ee,
                                  0, 0, w * 316 / 360, h * 30 / 640);
    app->debug_body = make_label(app->debug_panel, app->font_sub,
                                 0xe5f0f6, 0, h * 34 / 640, w * 316 / 360, h * 524 / 640);
    lv_label_set_long_mode(app->debug_body, LV_LABEL_LONG_WRAP);
    app->debug_footer = make_label(app->debug_panel, app->font_sub,
                                   0x8ed6b2, 0, h * 564 / 640, w * 316 / 360, h * 28 / 640);
    lv_obj_add_flag(app->debug_panel, LV_OBJ_FLAG_HIDDEN);
}

static void init_ui(music_app_t *app)
{
    lv_obj_set_style_bg_color(lv_screen_active(), lv_color_hex(0x0b1218), 0);
    /* Keep <= 6 compact FreeType handles to stay well inside the 256-glyph cache */
    app->font_title = load_font(FONT_TITLE_PATH, sy(app, 27));
    app->font_body = load_font(FONT_BODY_PATH, sy(app, 18));
    app->font_sub = load_font(FONT_BODY_PATH, sy(app, 15));
    app->font_num = load_font(FONT_DISPLAY_PATH, sy(app, 23));
    app->font_badge = load_font(FONT_DISPLAY_PATH, sy(app, 17));
    app->font_icon = load_font(FONT_ICON_PATH, sy(app, 17));
    app->chinese = app->font_body != NULL;

    app->shown_track = MUSIC_NO_TRACK;
    app->shown_bits = UINT_MAX;
    app->shown_lib_bits = UINT_MAX;
    app->shown_volume = UINT_MAX;
    app->shown_elapsed = UINT_MAX;
    app->shown_duration = UINT_MAX;
    app->shown_state = -1;
    app->shown_lib_sel = SIZE_MAX;
    app->shown_lib_page = SIZE_MAX;
    app->shown_mini_state = -1;
    app->shown_mini_track = MUSIC_NO_TRACK;
    app->shown_mini_elapsed = UINT_MAX;
    app->shown_mini_dur = UINT_MAX;

    init_library_ui(app);
    init_playback_ui(app);
    init_debug_ui(app);
    lv_obj_update_layout(lv_screen_active());
}

static void show_pane(music_app_t *app, bool playing)
{
    app->playing = playing;
    lv_obj_set_flag(app->lib_view, LV_OBJ_FLAG_HIDDEN, playing);
    lv_obj_set_flag(app->pb_view, LV_OBJ_FLAG_HIDDEN, !playing);
}

static void refresh_debug(music_app_t *app)
{
    char text[1536];
    music_debug_format(&app->audio, app->codec_card, app->debug_page, text, sizeof(text));
    lv_label_set_text(app->debug_title, music_debug_title(app->debug_page));
    lv_label_set_text(app->debug_body, text);
    lv_label_set_text(app->debug_footer, music_debug_hint(app->debug_page));
    app->debug_last_ms = monotonic_ms();
}

static void update_library_meta(music_app_t *app)
{
    unsigned bits = atomic_load(&app->audio.pcm_bits);
    if (app->shown_lib_bits == bits && app->shown_lib_page != SIZE_MAX)
        return;
    if (app->codec_card < 0) {
        lv_label_set_text_fmt(app->lib_meta, "%zu %s", app->library.count,
                              tr(app, "首歌曲  ·  声卡未检测到", "tracks  ·  card missing"));
    } else if (bits) {
        lv_label_set_text_fmt(app->lib_meta, "%zu %s  ·  %u-bit 播放中", app->library.count,
                              tr(app, "首歌曲", "tracks"), bits);
    } else {
        lv_label_set_text_fmt(app->lib_meta, "%zu %s", app->library.count,
                              tr(app, "首歌曲  ·  24-bit / 48kHz 就绪", "tracks  ·  24-bit / 48kHz ready"));
    }
    app->shown_lib_bits = bits;
}

static void update_mini_bar(music_app_t *app)
{
    bool running = atomic_load(&app->audio.running);
    int state = atomic_load(&app->audio.state);
    bool visible = running && (state == MUSIC_PLAYING || state == MUSIC_PAUSED ||
                               state == MUSIC_LOADING || state == MUSIC_SWITCHING);
    if (visible != app->shown_mini_visible) {
        lv_obj_set_flag(app->mini_card, LV_OBJ_FLAG_HIDDEN, !visible);
        lv_obj_set_flag(app->lib_hint, LV_OBJ_FLAG_HIDDEN, visible);
        app->shown_mini_visible = visible;
    }
    if (!visible)
        return;

    unsigned idx = atomic_load(&app->audio.current_track);
    if (idx < app->library.count && idx != app->shown_mini_track) {
        char title[256], artist[128], ext[16];
        parse_track_meta(app->library.tracks[idx], title, sizeof(title),
                         artist, sizeof(artist), ext, sizeof(ext));
        set_title_text(app->mini_title, title);
        app->shown_mini_track = idx;
    }
    if (state != app->shown_mini_state) {
        if (app->font_icon)
            lv_label_set_text(app->mini_icon, state == MUSIC_PAUSED ? FA_PAUSE : FA_PLAY);
        else
            lv_label_set_text(app->mini_icon, state == MUSIC_PAUSED ? "||" : ">");
        app->shown_mini_state = state;
    }
    unsigned el = atomic_load(&app->audio.elapsed);
    unsigned dur = atomic_load(&app->audio.duration);
    if (el != app->shown_mini_elapsed || dur != app->shown_mini_dur) {
        char s1[16], s2[16];
        format_mmss(el, s1, sizeof(s1));
        if (dur) {
            format_mmss(dur, s2, sizeof(s2));
            lv_label_set_text_fmt(app->mini_time, "%s / %s", s1, s2);
        } else {
            lv_label_set_text(app->mini_time, s1);
        }
        app->shown_mini_elapsed = el;
        app->shown_mini_dur = dur;
    }
}

static void show_library(music_app_t *app)
{
    music_library_t *lib = &app->library;
    show_pane(app, false);
    update_library_meta(app);
    lv_obj_set_flag(app->lib_empty, LV_OBJ_FLAG_HIDDEN, lib->count != 0);

    size_t page = lib->selected / ROWS;
    size_t start = page * ROWS;
    bool page_changed = page != app->shown_lib_page;
    bool sel_changed = lib->selected != app->shown_lib_sel;

    if (page_changed || sel_changed) {
        for (unsigned i = 0; i < ROWS; ++i) {
            size_t at = start + i;
            lib_row_ui_t *r = &app->rows[i];
            bool valid = at < lib->count;
            lv_obj_set_flag(r->card, LV_OBJ_FLAG_HIDDEN, !valid);
            lv_obj_set_flag(r->div, LV_OBJ_FLAG_HIDDEN, !valid);
            if (!valid)
                continue;

            bool selected = at == lib->selected;
            bool hide_div = selected || (at + 1 == lib->selected) || (i + 1 == ROWS) || (at + 1 == lib->count);
            lv_obj_set_flag(r->div, LV_OBJ_FLAG_HIDDEN, hide_div);

            lv_obj_set_style_bg_opa(r->card, selected ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
            lv_obj_set_style_border_width(r->card, selected ? 2 : 0, 0);
            lv_obj_set_style_text_color(r->title, lv_color_hex(selected ? 0xf2f8fc : 0xd2deea), 0);
            lv_obj_set_style_text_color(r->sub, lv_color_hex(selected ? 0x9adbf5 : 0x8ea8be), 0);
            lv_obj_set_style_border_color(r->badge, lv_color_hex(selected ? 0x3ec5f0 : 0x2e4254), 0);

            char title[256], artist[128], ext[16];
            parse_track_meta(lib->tracks[at], title, sizeof(title),
                             artist, sizeof(artist), ext, sizeof(ext));
            set_title_text(r->title, title);
            if (page_changed) {
                if (artist[0])
                    lv_label_set_text(r->sub, artist);
                else
                    lv_label_set_text(r->sub, strcasecmp(ext, "MP3") == 0
                                                  ? tr(app, "本地音频", "Audio track")
                                                  : tr(app, "本地无损音频", "Lossless audio"));
                lv_obj_t *bl = lv_obj_get_child(r->badge, 0);
                if (bl)
                    lv_label_set_text(bl, ext);
            }
        }
        app->shown_lib_page = page;
        app->shown_lib_sel = lib->selected;
    }
    update_mini_bar(app);
}

static void show_playback(music_app_t *app)
{
    static const char *const en[] = {
        "Buffering", "Playing", "Paused", "Finished",
        "Cannot decode", "Card missing", "Audio error", "Switching"
    };
    static const char *const zh[] = {
        "正在加载", "正在播放", "已暂停", "播放完毕",
        "文件无法解码", "未检测到声卡", "音频输出失败", "正在切歌"
    };

    unsigned index = atomic_load(&app->audio.current_track);
    int state = atomic_load(&app->audio.state);
    unsigned bits = atomic_load(&app->audio.pcm_bits);
    bool tone = atomic_load(&app->audio.test_tone);
    unsigned elapsed = atomic_load(&app->audio.elapsed);
    unsigned duration = atomic_load(&app->audio.duration);
    unsigned volume = atomic_load(&app->audio.volume);

    if (state == MUSIC_NO_CARD)
        app->codec_card = -1;

    char title[256] = "", artist[128] = "", ext[16] = "PCM";
    if (index < app->library.count) {
        parse_track_meta(app->library.tracks[index], title, sizeof(title),
                         artist, sizeof(artist), ext, sizeof(ext));
    }

    bool track_changed = (index < app->library.count && index != app->shown_track);
    if (track_changed) {
        set_hero_title(app, title);
        lv_label_set_text_fmt(app->pb_track_idx, "TRACK %02u / %02zu",
                              index + 1u, app->library.count);
        lv_label_set_text(app->pb_artist, artist[0]
                                              ? artist
                                              : tr(app, "本地音乐专辑", "Local Track"));
        app->shown_track = index;
    }

    if (track_changed || state != app->shown_state || bits != app->shown_bits || tone != app->shown_tone) {
        lv_obj_t *bl = lv_obj_get_child(app->pb_badge, 0);
        if (bl) {
            if (tone)
                lv_label_set_text_fmt(bl, "1KHZ TEST · %uB", bits ? bits : 24u);
            else
                lv_label_set_text_fmt(bl, "%s · %u/48", ext, bits ? bits : 24u);
            lv_obj_set_style_text_color(bl, lv_color_hex(tone ? 0x3ec5f0 : 0x9adbf5), 0);
        }

        bool err_state = (state >= MUSIC_BAD_FILE && state <= MUSIC_PCM_ERROR);
        lv_obj_set_style_text_color(app->pb_subtitle, lv_color_hex(err_state ? 0xff8b8b : 0x8ea8be), 0);
        if (err_state) {
            lv_label_set_text(app->pb_subtitle, tr(app, zh[state], en[state]));
        } else {
            lv_label_set_text_fmt(app->pb_subtitle, "%s  ·  TAC5242 %u-bit",
                                  strcasecmp(ext, "MP3") == 0
                                      ? tr(app, "本地音频", "Audio")
                                      : tr(app, "无损音频", "Lossless Audio"),
                                  bits ? bits : 24u);
        }

        int s_idx = (state >= 0 && state <= MUSIC_SWITCHING) ? state : MUSIC_PLAYING;
        lv_label_set_text(app->pb_status_text, tr(app, zh[s_idx], en[s_idx]));
        if (app->font_icon)
            lv_label_set_text(app->pb_status_icon, state == MUSIC_PAUSED ? FA_PAUSE : FA_PLAY);
        else
            lv_label_set_text(app->pb_status_icon, state == MUSIC_PAUSED ? "||" : ">");

        lv_label_set_text(app->pb_nav.t3, state == MUSIC_PAUSED
                                               ? tr(app, "继续", "Resume")
                                               : (err_state ? tr(app, "重试", "Retry")
                                                            : tr(app, "暂停", "Pause")));
        app->shown_state = state;
        app->shown_bits = bits;
        app->shown_tone = tone;
    }

    if (elapsed != app->shown_elapsed || duration != app->shown_duration) {
        char cur[16], tot[16];
        format_mmss(elapsed, cur, sizeof(cur));
        lv_label_set_text(app->pb_time_cur, cur);
        if (duration) {
            format_mmss(duration, tot, sizeof(tot));
            lv_label_set_text(app->pb_time_tot, tot);
            unsigned dur_ms = duration * 1000u;
            unsigned clamped = elapsed > duration ? dur_ms : elapsed * 1000u;
            lv_bar_set_range(app->pb_progress, 0, (int32_t)dur_ms);
            lv_bar_set_value(app->pb_progress, (int32_t)clamped, LV_ANIM_OFF);
            update_knob_ms(app, clamped, dur_ms);
        } else {
            lv_label_set_text(app->pb_time_tot, "--:--");
            lv_bar_set_range(app->pb_progress, 0, 1);
            lv_bar_set_value(app->pb_progress, 0, LV_ANIM_OFF);
            update_knob_ms(app, 0, 0);
        }
        app->shown_elapsed = elapsed;
        app->shown_duration = duration;
    }

    if (volume != app->shown_volume) {
        lv_bar_set_value(app->pb_vol_bar, (int32_t)volume, LV_ANIM_OFF);
        lv_label_set_text_fmt(app->pb_vol_pct, "%u%%", volume);
        if (app->font_icon)
            lv_label_set_text(app->pb_vol_icon, volume == 0 ? FA_VOL_MUTE : FA_VOL_UP);
        app->shown_volume = volume;
    }
}

static void set_debug_open(music_app_t *app, bool open)
{
    app->debug_open = open;
    lv_obj_set_flag(app->debug_panel, LV_OBJ_FLAG_HIDDEN, !open);
    if (open) {
        lv_obj_move_foreground(app->debug_panel);
        refresh_debug(app);
    } else if (app->playing) {
        app->shown_state = -1;
        show_playback(app);
    } else {
        app->shown_lib_page = SIZE_MAX;
        show_library(app);
    }
}

static void play(music_app_t *app, unsigned index)
{
    app->codec_card = music_codec_card();
    music_audio_play(&app->audio, app->library.tracks, (unsigned)app->library.count, index);
    app->shown_track = MUSIC_NO_TRACK;
    app->shown_state = -1;
    app->shown_elapsed = UINT_MAX;
    app->shown_duration = UINT_MAX;
    show_pane(app, true);
    show_playback(app);
}

static bool dispatch_key(music_app_t *app, iv_key_t key, bool *need_debug_refresh)
{
    music_library_t *lib = &app->library;
    if (app->debug_open) {
        if (key == IV_KEY_BACK) {
            set_debug_open(app, false);
            return true;
        }
        if (key == IV_KEY_PREV) {
            app->debug_page = (app->debug_page + MUSIC_DEBUG_PAGES - 1) % MUSIC_DEBUG_PAGES;
            *need_debug_refresh = true;
        } else if (key == IV_KEY_NEXT) {
            app->debug_page = (app->debug_page + 1) % MUSIC_DEBUG_PAGES;
            *need_debug_refresh = true;
        } else if (key == IV_KEY_ENTER) {
            if (app->debug_page == 2) {
                atomic_store(&app->audio.force_16bit, !atomic_load(&app->audio.force_16bit));
                music_audio_reopen(&app->audio);
            } else if (app->debug_page == 3) {
                atomic_store(&app->audio.test_tone, !atomic_load(&app->audio.test_tone));
            }
            *need_debug_refresh = true;
        }
        return true;
    }

    if (!app->playing) {
        if (key == IV_KEY_BACK)
            return false;
        if (lib->count && key == IV_KEY_ENTER) {
            play(app, (unsigned)lib->selected);
        } else if (lib->count && (key == IV_KEY_PREV || key == IV_KEY_NEXT)) {
            if (key == IV_KEY_PREV)
                lib->selected = lib->selected ? lib->selected - 1 : lib->count - 1;
            else
                lib->selected = (lib->selected + 1) % lib->count;
            show_library(app);
        }
        return true;
    }

    if (key == IV_KEY_BACK) {
        unsigned current = atomic_load(&app->audio.current_track);
        if (current < lib->count)
            lib->selected = current;
        app->shown_lib_sel = SIZE_MAX;
        show_library(app);
        return true;
    }

    int state = atomic_load(&app->audio.state);
    unsigned volume = atomic_load(&app->audio.volume);
    unsigned current = atomic_load(&app->audio.current_track);
    if (key == IV_KEY_PREV && volume)
        atomic_store(&app->audio.volume, volume - 1);
    else if (key == IV_KEY_NEXT && volume < 100)
        atomic_store(&app->audio.volume, volume + 1);
    else if (key == IV_KEY_ENTER) {
        if (state >= MUSIC_FINISHED && state <= MUSIC_PCM_ERROR)
            play(app, current);
        else
            atomic_store(&app->audio.pause, !atomic_load(&app->audio.pause));
    }
    return true;
}

static bool process_input(music_app_t *app, bool *need_debug_refresh)
{
    hal_input_event_t ev;
    uint32_t now = monotonic_ms();
    while (hal_input_next_event(&app->platform.input, &ev)) {
        if (ev.key == HAL_KEY_3) {
            if (ev.pressed) {
                if (!ev.repeat) {
                    app->key3_down = true;
                    app->key3_down_ms = now;
                    app->key3_long_fired = false;
                }
            } else {
                bool was_long = app->key3_long_fired;
                app->key3_down = false;
                app->key3_long_fired = false;
                if (!was_long && !dispatch_key(app, IV_KEY_ENTER, need_debug_refresh))
                    return false;
            }
            continue;
        }
        if (!ev.pressed)
            continue;
        iv_key_t key = IV_KEY_NONE;
        switch (ev.key) {
        case HAL_KEY_1: key = IV_KEY_PREV; break;
        case HAL_KEY_2: key = IV_KEY_NEXT; break;
        case HAL_KEY_4: key = IV_KEY_BACK; break;
        default: break;
        }
        if (key != IV_KEY_NONE && !dispatch_key(app, key, need_debug_refresh))
            return false;
    }
    if (app->key3_down && !app->key3_long_fired && (now - app->key3_down_ms >= KEY3_LONG_MS)) {
        app->key3_long_fired = true;
        set_debug_open(app, !app->debug_open);
    }
    return true;
}

static void idle_with_input(const music_app_t *app, uint32_t ms)
{
    int nfds = app->platform.input.fd_count;
    if (nfds <= 0) {
        hal_idle(ms);
        return;
    }
    if (nfds > HAL_INPUT_MAX_FDS)
        nfds = HAL_INPUT_MAX_FDS;
    struct pollfd pfds[HAL_INPUT_MAX_FDS];
    for (int i = 0; i < nfds; ++i) {
        pfds[i].fd = app->platform.input.fds[i];
        pfds[i].events = POLLIN;
        pfds[i].revents = 0;
    }
    (void)poll(pfds, (nfds_t)nfds, (int)ms);
}

/* Single scanout FB mounted once at init + 1/10-screen PARTIAL flush (drm_app_neo model) */
static void partial_flush_cb(lv_display_t *display, const lv_area_t *area, uint8_t *px_map)
{
    music_app_t *app = lv_display_get_user_data(display);
    const hal_buffer_t *fb = &app->platform.buffers[0];
    int32_t x1 = area->x1 < 0 ? 0 : area->x1;
    int32_t y1 = area->y1 < 0 ? 0 : area->y1;
    int32_t w = lv_area_get_width(area);
    int32_t h = lv_area_get_height(area);
    if (x1 + w > app->platform.width)
        w = app->platform.width - x1;
    if (y1 + h > app->platform.height)
        h = app->platform.height - y1;

    if (w > 0 && h > 0 && fb->vaddr) {
        uint32_t line_bytes = (uint32_t)w * 2u;
        uint8_t *dst = (uint8_t *)fb->vaddr + (size_t)y1 * fb->pitch + (size_t)x1 * 2u;
        const uint8_t *src = px_map;
        if (x1 == 0 && w == app->platform.width && fb->pitch == line_bytes) {
            memcpy(dst, src, (size_t)line_bytes * (size_t)h);
        } else {
            for (int32_t y = 0; y < h; ++y) {
                memcpy(dst, src, line_bytes);
                dst += fb->pitch;
                src += line_bytes;
            }
        }
    }
    lv_display_flush_ready(display);
}

static void setup_partial_display(music_app_t *app)
{
    lv_display_t *disp = app->platform.display;
    size_t fb_bytes = (size_t)app->platform.buffers[0].pitch * (size_t)app->platform.height;
    if (app->platform.buffers[0].vaddr && fb_bytes > 0)
        memset(app->platform.buffers[0].vaddr, 0, fb_bytes);

    int32_t chunk_h = app->platform.height / 10;
    if (chunk_h < 16)
        chunk_h = app->platform.height;
    size_t partial_sz = (size_t)app->platform.width * (size_t)chunk_h * 2u;
    if (posix_memalign(&app->partial_buf, 32, partial_sz) == 0 && app->partial_buf) {
        lv_display_set_user_data(disp, app);
        lv_display_set_flush_cb(disp, partial_flush_cb);
        lv_display_set_buffers(disp, app->partial_buf, NULL, (uint32_t)partial_sz,
                               LV_DISPLAY_RENDER_MODE_PARTIAL);
    }
    lv_timer_t *rt = lv_display_get_refr_timer(disp);
    if (rt)
        lv_timer_set_period(rt, 16);
}

static bool tick(void *data)
{
    music_app_t *app = data;
    if (stopping)
        return false;

    bool need_debug_refresh = false;
    if (!process_input(app, &need_debug_refresh))
        return false;

    if (app->debug_open) {
        if (need_debug_refresh || monotonic_ms() - app->debug_last_ms >= DEBUG_REFRESH_MS)
            refresh_debug(app);
    } else if (!app->playing) {
        update_library_meta(app);
        update_mini_bar(app);
    } else {
        show_playback(app);
    }

    uint32_t wait_ms = lv_timer_handler();
    if (app->key3_down && wait_ms > 16)
        wait_ms = 16;
    else if (wait_ms > 20)
        wait_ms = 20;
    else if (wait_ms < 2)
        wait_ms = 2;
    idle_with_input(app, wait_ms);
    return true;
}

int main(int argc, char **argv)
{
    if (argc == 3 && !strcmp(argv[1], "--probe"))
        return music_audio_probe(argv[2]);
    if (argc > 2)
        return 2;

    static music_app_t app;
    const char *initial = argc == 2 ? argv[1] : NULL;
    char *directory = initial ? strdup(initial) : NULL;
    if (initial && !directory)
        return 1;
    const char *scan_path = "/sd/music";
    if (directory) {
        char *slash = strrchr(directory, '/');
        if (slash)
            slash[slash == directory ? 1 : 0] = '\0';
        scan_path = slash ? directory : ".";
    }
    music_library_open(&app.library, scan_path, initial);
    free(directory);
    if (!iv_platform_init(&app.platform)) {
        music_library_close(&app.library);
        return 1;
    }
    setup_partial_display(&app);
    signal(SIGTERM, stop_signal);
    signal(SIGINT, stop_signal);
    atomic_store(&app.audio.volume, INITIAL_VOLUME);
    app.codec_card = music_codec_card();
    init_ui(&app);
    show_library(&app);
    if (initial && app.library.count &&
        !strcmp(music_basename(app.library.tracks[app.library.selected]), music_basename(initial)))
        play(&app, (unsigned)app.library.selected);
    {
        hal_input_event_t stale;
        while (hal_input_next_event(&app.platform.input, &stale)) {}
    }
    hal_run(tick, &app);
    music_audio_stop(&app.audio);
    lv_display_set_user_data(app.platform.display, &app.platform);
    iv_platform_destroy(&app.platform);
    free(app.partial_buf);

    lv_font_t *fonts[] = {
        app.font_title, app.font_body, app.font_sub,
        app.font_num, app.font_badge, app.font_icon
    };
    for (unsigned i = 0; i < sizeof(fonts) / sizeof(fonts[0]); ++i) {
        if (fonts[i])
            lv_freetype_font_delete(fonts[i]);
    }
    music_library_close(&app.library);
    return 0;
}
