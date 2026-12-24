#define _DEFAULT_SOURCE
#define _POSIX_C_SOURCE 200809L
#include "attitude.h"
#include "epass_dialogs.h"
#include "epass_key_indicator.h"
#include "epass_storage.h"
#include "epass_theme.h"
#include "platform.h"
#include "sensor.h"
#include "wp_library.h"
#include "wp_vdec.h"

#include <lvgl.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifndef FONT_BODY_PATH
#define FONT_BODY_PATH "/usr/share/fonts/epass/SourceHanSansSC-Regular.otf"
#endif
#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

enum {
    MENU_ROWS = 11,
    IMU_INTERVAL_MS = 8,
    RETRY_PROBE_MS = 1500,
    KEY_LONG_MS = EPASS_KEY_HOLD_MS,
    HUD_AUTOHIDE_MS = 4000,
    FPS_WINDOW_MS = 500,
    CALIBRATION_MIN_VISIBLE_MS = 400,
};

/* Mode index 0 = LOCKED (zero reference fixed); 1..5 = continuous SLERP recenter speeds. */
enum {
    RECENTER_COUNT = WP_RECENTER_COUNT,
    RECENTER_DEFAULT_IDX = 1,
};

typedef enum {
    APP_STATE_MENU = 0,
    APP_STATE_VIEW,
} app_state_t;

typedef struct {
    bool down;
    bool long_fired;
    uint64_t down_ms;
} key_hold_t;

typedef struct {
    lv_obj_t *card;
    lv_obj_t *title, *badge;
} menu_row_ui_t;

typedef struct {
    wp_platform_t platform;
    wp_library_t library;
    wp_session_t session;
    bool confirm_apply;
    bool motion_started;
    lv_obj_t *footer, *hint, *panel_title, *panel_keys;
    lv_obj_t *info_title, *info_meta, *counter_lbl, *scroll_thumb;
    int list_first;
    int menu_actions[4];
    epass_adjust_t nav_hold;
    epass_popup_menu_t menu_ui;
    epass_confirm_t confirm_ui;
    epass_key_indicator_t indicator;
    wp_vdec_t *vdec;
    imu_sensor_t sensor;
    attitude_t attitude;

    app_state_t state;
    bool direct_launch;
    bool calibration_visible;
    bool calibration_skipped;
    vec3_t last_accel;
    uint64_t calibration_opened_ms;
    uint64_t calibration_ready_ms;
    int selected;
    int active_wp;

    bool imu_online;
    float smooth_gx;
    float smooth_gy;
    bool smooth_init;

    size_t recenter_idx;
    unsigned sensitivity;
    bool pref_dirty;
    uint64_t pref_due, last_motion;
    int cur_ix;
    int cur_iy;
    int grid_nx;
    int grid_ny;
    int center_idx;
    unsigned time_frames, timeline_fps, last_sample;
    uint64_t timeline_start_ms, last_timeline_tick;
    float max_tilt_deg;

    bool hud_visible;
    uint64_t hud_deadline_ms;
    uint64_t next_imu_ms;
    uint64_t next_probe_ms;
    uint64_t prev_sample_ms;
    uint64_t last_recenter_ms;
    uint64_t last_ui_refresh_ms;
    uint64_t fps_win_start_ms;
    uint64_t fps_last_flip_ms;
    unsigned int fps_flips;
    float cur_fps;
    float dec_ms_avg;
    key_hold_t holds[HAL_KEY_COUNT];

    lv_font_t *font_title;
    lv_font_t *font_body;
    lv_font_t *font_sub;

    /* Menu display widgets (menu_disp) */
    lv_obj_t *menu_heading;
    lv_obj_t *menu_imu_pill;
    lv_obj_t *menu_empty;
    menu_row_ui_t rows[MENU_ROWS];
    lv_obj_t *calibration_overlay;
    lv_obj_t *calibration_progress;
    lv_obj_t *calibration_status;

    /* Bottom HUD overlay widgets (hud_disp) */
    lv_obj_t *hud_title;
    lv_obj_t *hud_recenter;
    lv_obj_t *hud_imu;
    lv_obj_t *hud_help;
} wp_app_t;

static volatile sig_atomic_t stopping;

static void stop_signal(int sig)
{
    (void)sig;
    stopping = 1;
}



static int sx(const wp_app_t *a, int v) { return v * a->platform.width / 360; }
static int sy(const wp_app_t *a, int v) { return v * a->platform.height / 640; }

static lv_font_t *load_font_or_null(const char *path, int px)
{
    if (!path || access(path, R_OK) != 0)
        return NULL;
    return lv_freetype_font_create(path, LV_FREETYPE_FONT_RENDER_MODE_BITMAP,
                                   (uint32_t)px, LV_FREETYPE_FONT_STYLE_NORMAL);
}

static const lv_font_t *pick_font(const lv_font_t *preferred)
{
    return preferred ? preferred : LV_FONT_DEFAULT;
}

static const char *tr(const wp_app_t *a, const char *cn, const char *ascii)
{
    return a->font_body ? cn : ascii;
}

static lv_obj_t *make_label(lv_obj_t *parent, const lv_font_t *font, uint32_t hex,
                            int x, int y, int w, int h)
{
    lv_obj_t *lbl = lv_label_create(parent);
    lv_obj_set_pos(lbl, x, y);
    lv_obj_set_size(lbl, w, h);
    lv_obj_set_style_text_font(lbl, font, 0);
    lv_obj_set_style_text_color(lbl, lv_color_hex(hex), 0);
    lv_label_set_long_mode(lbl, LV_LABEL_LONG_DOT);
    return lbl;
}

static void init_menu_ui(wp_app_t *a)
{
    lv_display_set_default(a->platform.menu_disp);
    lv_obj_t *scr = lv_display_get_screen_active(a->platform.menu_disp);
    lv_obj_set_style_bg_color(scr, lv_color_hex(EPASS_COL_BG_LIST), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);

    lv_obj_t *header = lv_obj_create(scr);
    lv_obj_remove_style_all(header);
    lv_obj_remove_flag(header, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(header, a->platform.width, sy(a, 48));
    lv_obj_set_style_bg_opa(header, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(header, lv_color_hex(EPASS_COL_HEADER), 0);

    a->menu_heading = make_label(header, pick_font(a->font_title), EPASS_COL_TEXT,
                                 sx(a, 14), sy(a, 9), sx(a, 176), sy(a, 34));
    lv_label_set_text(a->menu_heading, tr(a, "壁纸管理", "Wallpapers"));

    a->menu_imu_pill = make_label(header, pick_font(a->font_sub), EPASS_COL_WARN,
                                  sx(a, 192), sy(a, 14), sx(a, 82), sy(a, 24));
    lv_obj_set_style_text_align(a->menu_imu_pill, LV_TEXT_ALIGN_RIGHT, 0);

    a->counter_lbl = make_label(header, pick_font(a->font_sub), 0xb8b8b8,
                                sx(a, 276), sy(a, 14), sx(a, 70), sy(a, 24));
    lv_obj_set_style_text_align(a->counter_lbl, LV_TEXT_ALIGN_RIGHT, 0);

    /* Unified 68px second info bar matching sonix_music / recorder / video_player. */
    lv_obj_t *info = lv_obj_create(scr);
    lv_obj_remove_style_all(info);
    lv_obj_remove_flag(info, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(info, 0, sy(a, 48));
    lv_obj_set_size(info, a->platform.width, sy(a, 68));
    lv_obj_set_style_bg_opa(info, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(info, lv_color_hex(EPASS_COL_INFO), 0);
    lv_obj_set_style_border_side(info, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_border_width(info, 1, 0);
    lv_obj_set_style_border_color(info, lv_color_hex(EPASS_COL_DIVIDER), 0);

    a->info_title = make_label(info, pick_font(a->font_body), EPASS_COL_TEXT,
                               sx(a, 14), sy(a, 8), sx(a, 332), sy(a, 26));
    lv_label_set_long_mode(a->info_title, LV_LABEL_LONG_SCROLL_CIRCULAR);
    a->info_meta = make_label(info, pick_font(a->font_sub), EPASS_COL_SUBTEXT,
                              sx(a, 14), sy(a, 40), sx(a, 332), sy(a, 22));
    lv_label_set_long_mode(a->info_meta, LV_LABEL_LONG_DOT);

    for (int i = 0; i < MENU_ROWS; i++) {
        lv_obj_t *card = lv_obj_create(scr);
        lv_obj_remove_style_all(card);
        lv_obj_set_pos(card, sx(a, 10), sy(a, 122 + i * 42));
        lv_obj_set_size(card, sx(a, 336), sy(a, 37));
        lv_obj_set_style_radius(card, sx(a, 6), 0);
        lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(card, lv_color_hex(EPASS_COL_ROW), 0);
        lv_obj_set_style_bg_color(card, lv_color_hex(EPASS_COL_ROW_FOCUS), LV_STATE_FOCUSED);
        lv_obj_set_style_outline_width(card, sx(a, 2), LV_STATE_FOCUSED);
        lv_obj_set_style_outline_color(card, lv_color_hex(EPASS_COL_ACCENT), LV_STATE_FOCUSED);
        lv_obj_set_style_outline_opa(card, LV_OPA_COVER, LV_STATE_FOCUSED);
        lv_obj_remove_flag(card, LV_OBJ_FLAG_SCROLLABLE);

        a->rows[i].card = card;
        a->rows[i].title = make_label(card, pick_font(a->font_body), EPASS_COL_TEXT,
                                      sx(a, 12), sy(a, 4), sx(a, 222), sy(a, 28));
        a->rows[i].badge = make_label(card, pick_font(a->font_sub), 0x9ea8b8,
                                      sx(a, 236), sy(a, 7), sx(a, 88), sy(a, 23));
        lv_obj_set_style_text_align(a->rows[i].badge, LV_TEXT_ALIGN_RIGHT, 0);
    }

    a->scroll_thumb = lv_obj_create(scr);
    lv_obj_remove_style_all(a->scroll_thumb);
    lv_obj_remove_flag(a->scroll_thumb, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(a->scroll_thumb, sx(a, 353), sy(a, 124));
    lv_obj_set_size(a->scroll_thumb, sx(a, 3), sy(a, 76));
    lv_obj_set_style_radius(a->scroll_thumb, 1, 0);
    lv_obj_set_style_bg_opa(a->scroll_thumb, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(a->scroll_thumb, lv_color_hex(EPASS_COL_SCROLL), 0);
    lv_obj_add_flag(a->scroll_thumb, LV_OBJ_FLAG_HIDDEN);

    a->menu_empty = make_label(scr, pick_font(a->font_body), 0xd4e2ee,
                               sx(a, 24), sy(a, 230), sx(a, 312), sy(a, 160));
    lv_label_set_long_mode(a->menu_empty, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(a->menu_empty, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(a->menu_empty, tr(a,
        "未找到壁纸\n请将素材包放到 /sd/assets/\n\n长按 3 重新扫描",
        "No wallpapers in /sd/assets/\nHold 3 to scan"));
    a->hint = make_label(scr, pick_font(a->font_sub), EPASS_COL_ACCENT,
                         sx(a, 14), sy(a, 588), sx(a, 332), sy(a, 22));
    a->footer = make_label(scr, pick_font(a->font_sub), EPASS_COL_MUTED,
                           sx(a, 14), sy(a, 610), sx(a, 332), sy(a, 22));

    a->calibration_overlay = lv_obj_create(scr);
    lv_obj_set_size(a->calibration_overlay, a->platform.width, a->platform.height);
    lv_obj_set_style_bg_color(a->calibration_overlay, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(a->calibration_overlay, LV_OPA_70, 0);
    lv_obj_set_style_border_width(a->calibration_overlay, 0, 0);
    lv_obj_set_style_pad_all(a->calibration_overlay, 0, 0);
    lv_obj_set_style_radius(a->calibration_overlay, 0, 0);
    lv_obj_remove_flag(a->calibration_overlay, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *panel = lv_obj_create(a->calibration_overlay);
    lv_obj_set_size(panel, sx(a, 280), sy(a, 168));
    lv_obj_center(panel);
    lv_obj_set_style_bg_color(panel, lv_color_hex(EPASS_COL_CARD), 0);
    lv_obj_set_style_bg_opa(panel, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(panel, lv_color_hex(EPASS_COL_CARD_BORDER), 0);
    lv_obj_set_style_border_width(panel, 1, 0);
    lv_obj_set_style_radius(panel, sx(a, 10), 0);
    lv_obj_set_style_pad_all(panel, 0, 0);
    lv_obj_remove_flag(panel, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *title = make_label(panel, pick_font(a->font_body), EPASS_COL_TEXT,
                                  sx(a, 16), sy(a, 16), sx(a, 248), sy(a, 28));
    lv_obj_set_style_text_align(title, LV_TEXT_ALIGN_CENTER, 0);
    a->panel_title = title;
    a->calibration_status = make_label(panel, pick_font(a->font_sub), EPASS_COL_SUBTEXT,
                                       sx(a, 16), sy(a, 52), sx(a, 248), sy(a, 44));
    lv_label_set_long_mode(a->calibration_status, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(a->calibration_status, LV_TEXT_ALIGN_CENTER, 0);
    a->calibration_progress = lv_bar_create(panel);
    lv_obj_set_pos(a->calibration_progress, sx(a, 16), sy(a, 106));
    lv_obj_set_size(a->calibration_progress, sx(a, 248), sy(a, 6));
    lv_bar_set_range(a->calibration_progress, 0, IMU_CALIBRATION_SAMPLES);
    lv_obj_set_style_bg_color(a->calibration_progress, lv_color_hex(0x34404b), LV_PART_MAIN);
    lv_obj_set_style_bg_color(a->calibration_progress, lv_color_hex(EPASS_COL_BTN_FOCUS), LV_PART_INDICATOR);

    lv_obj_t *skip = make_label(panel, pick_font(a->font_sub), EPASS_COL_MUTED,
                                sx(a, 16), sy(a, 128), sx(a, 248), sy(a, 24));
    lv_obj_set_style_text_align(skip, LV_TEXT_ALIGN_CENTER, 0);
    a->panel_keys = skip;
    lv_obj_add_flag(a->calibration_overlay, LV_OBJ_FLAG_HIDDEN);

    epass_popup_menu_init(&a->menu_ui, a->platform.width, a->platform.height,
                          pick_font(a->font_body), pick_font(a->font_sub));
    epass_confirm_init(&a->confirm_ui, a->platform.width, a->platform.height,
                       pick_font(a->font_body), pick_font(a->font_sub));
    epass_key_indicator_init(&a->indicator, pick_font(a->font_body), pick_font(a->font_sub));
}

static void init_hud_ui(wp_app_t *a)
{
    lv_display_set_default(a->platform.hud_disp);
    lv_obj_t *scr = lv_display_get_screen_active(a->platform.hud_disp);
    int w = a->platform.width;
    int h = a->platform.hud_height;

    lv_obj_set_style_bg_color(scr, lv_color_hex(0x181818), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_set_style_border_side(scr, LV_BORDER_SIDE_TOP, 0);
    lv_obj_set_style_border_width(scr, 2, 0);
    lv_obj_set_style_border_color(scr, lv_color_hex(0x414141), 0);

    a->hud_title = make_label(scr, pick_font(a->font_body), 0xf0f6fc,
                              sx(a, 14), h * 10 / 142, w - sx(a, 140), h * 28 / 142);
    a->hud_recenter = make_label(scr, pick_font(a->font_sub), 0x62b5ff,
                             w - sx(a, 126), h * 12 / 142, sx(a, 112), h * 26 / 142);
    lv_obj_set_style_text_align(a->hud_recenter, LV_TEXT_ALIGN_RIGHT, 0);

    a->hud_imu = make_label(scr, pick_font(a->font_sub), 0x50da9a,
                            sx(a, 14), h * 46 / 142, w - sx(a, 28), h * 44 / 142);
    lv_label_set_long_mode(a->hud_imu, LV_LABEL_LONG_WRAP);

    a->hud_help = make_label(scr, pick_font(a->font_sub), 0x8ea7be,
                             sx(a, 14), h * 83 / 142, w - sx(a, 28), h * 51 / 142);
    lv_label_set_long_mode(a->hud_help, LV_LABEL_LONG_WRAP);
}

static void refresh_menu_ui(wp_app_t *a)
{
    lv_label_set_text(a->hint, "");
    char foot[96];
    if (a->library.invalid_packages > 0) {
        snprintf(foot, sizeof foot,
                 tr(a, "长按 3 操作 · 4 退出 · 忽略 %d 无效包",
                    "Hold 3 Menu · 4 Exit · %d skipped"),
                 a->library.invalid_packages);
    } else {
        snprintf(foot, sizeof foot, "%s",
                 tr(a, "长按 3 操作    4 退出", "Hold 3 Menu    4 Exit"));
    }
    lv_label_set_text(a->footer, foot);

    char cnt[32];
    snprintf(cnt, sizeof cnt, "%d / %d", a->library.count > 0 ? a->selected + 1 : 0,
             a->library.count);
    lv_label_set_text(a->counter_lbl, cnt);

    if (a->library.count <= 0) {
        lv_label_set_text(a->info_title, tr(a, "暂无壁纸", "No wallpapers"));
        lv_label_set_text(a->info_meta, tr(a, "长按 3 重新扫描 /sd/assets/",
                                           "Hold 3 to scan /sd/assets/"));
        lv_obj_add_flag(a->scroll_thumb, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(a->menu_empty, LV_OBJ_FLAG_HIDDEN);
        if (a->library.invalid_packages > 0) {
            char empty_msg[192];
            snprintf(empty_msg, sizeof empty_msg,
                     tr(a,
                        "未找到有效壁纸\n已忽略 %d 个异常或缺失素材包\n\n长按 3 重新扫描",
                        "No valid wallpapers\nSkipped %d invalid package(s)\nHold 3 to scan"),
                     a->library.invalid_packages);
            lv_label_set_text(a->menu_empty, empty_msg);
        } else {
            lv_label_set_text(a->menu_empty, tr(a,
                "未找到壁纸\n请将素材包放到 /sd/assets/\n\n长按 3 重新扫描",
                "No wallpapers in /sd/assets/\nHold 3 to scan"));
        }
        for (int i = 0; i < MENU_ROWS; i++)
            lv_obj_add_flag(a->rows[i].card, LV_OBJ_FLAG_HIDDEN);
        return;
    }

    lv_obj_add_flag(a->menu_empty, LV_OBJ_FLAG_HIDDEN);
    const wp_entry_t *focus = &a->library.items[a->selected];
    bool linked = *a->session.current && *focus->uuid;
    lv_label_set_text(a->info_title, focus->title);
    if (focus->missing_audio) {
        lv_label_set_text(a->info_meta, tr(a, "音轨缺失，桌面将静音播放", "Missing audio, muted"));
    } else if (focus->video_only && !linked) {
        lv_label_set_text(a->info_meta, tr(a, "普通视频 · 请从新版主页打开管理", "Video · Open from desktop"));
    } else if (focus->video_only) {
        lv_label_set_text(a->info_meta, focus->has_audio
            ? tr(a, "普通视频 (含音轨) · 3 设为桌面", "Video (Audio) · 3 Set")
            : tr(a, "普通视频 (静音) · 3 设为桌面", "Video (Muted) · 3 Set"));
    } else if (!*focus->uuid) {
        lv_label_set_text(a->info_meta, tr(a, "旧版素材 · 仅供预览", "Legacy · Preview only"));
    } else {
        lv_label_set_text(a->info_meta, linked
            ? (focus->has_audio
                ? tr(a, "视差壁纸 (含音轨) · 长按 3 操作", "3D (Audio) · Hold 3 Menu")
                : tr(a, "视差壁纸 · 长按 3 操作", "3D · Hold 3 Menu"))
            : tr(a, "视差壁纸 · 仅供预览", "3D · Preview only"));
    }

    int limit = a->library.count > MENU_ROWS ? a->library.count - MENU_ROWS : 0;
    if (a->list_first > limit)
        a->list_first = limit;
    if (a->selected < a->list_first)
        a->list_first = a->selected;
    if (a->selected - a->list_first >= MENU_ROWS)
        a->list_first = a->selected - MENU_ROWS + 1;

    if (limit > 0) {
        lv_obj_remove_flag(a->scroll_thumb, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_y(a->scroll_thumb, sy(a, 124 + 380 * a->list_first / limit));
    } else {
        lv_obj_add_flag(a->scroll_thumb, LV_OBJ_FLAG_HIDDEN);
    }

    for (int i = 0; i < MENU_ROWS; i++) {
        int idx = a->list_first + i;
        if (idx >= a->library.count) {
            lv_obj_add_flag(a->rows[i].card, LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        lv_obj_remove_flag(a->rows[i].card, LV_OBJ_FLAG_HIDDEN);
        const wp_entry_t *e = &a->library.items[idx];
        bool sel = (idx == a->selected);

        if (sel)
            lv_obj_add_state(a->rows[i].card, LV_STATE_FOCUSED);
        else
            lv_obj_remove_state(a->rows[i].card, LV_STATE_FOCUSED);
        lv_label_set_text(a->rows[i].title, e->title);
        bool current = *e->uuid && !strcmp(e->uuid, a->session.current);
        const char *badge;
        uint32_t col;
        if (current) {
            badge = e->missing_audio ? tr(a, "当前·缺音", "Cur·NoA") : tr(a, "当前", "Active");
            col = e->missing_audio ? EPASS_COL_WARN : EPASS_COL_ACCENT;
        } else if (!*e->uuid) {
            badge = tr(a, "仅预览", "Preview");
            col = EPASS_COL_MUTED;
        } else if (e->missing_audio) {
            badge = e->video_only ? tr(a, "视频·缺音", "Vid·NoA") : tr(a, "3D·缺音", "3D·NoA");
            col = EPASS_COL_WARN;
        } else if (e->video_only) {
            badge = e->has_audio ? tr(a, "视频·音", "Vid·Aud") : tr(a, "视频", "Video");
            col = 0x9ea8b8;
        } else if (e->time_frames) {
            badge = tr(a, "动态3D", "Dyn·3D");
            col = 0x9ea8b8;
        } else {
            badge = e->has_audio ? tr(a, "3D·音", "3D·Aud") : "3D";
            col = 0x9ea8b8;
        }
        lv_label_set_text(a->rows[i].badge, badge);
        lv_obj_set_style_text_color(a->rows[i].badge, lv_color_hex(col), 0);
    }
}

static void refresh_motion_status(wp_app_t *a)
{
    const char *status = !a->motion_started ? "" : !a->imu_online ? tr(a, "IMU 离线", "IMU OFFLINE")
                         : !a->attitude.ready ? tr(a, "校准中", "Calibrating") : "";
    if (strcmp(lv_label_get_text(a->menu_imu_pill), status) != 0)
        lv_label_set_text(a->menu_imu_pill, status);
    if (!a->calibration_visible)
        return;

    const char *prompt = !a->imu_online ? tr(a, "未检测到姿态传感器，正在重试。",
                                                "Motion sensor unavailable. Retrying.")
                         : a->attitude.ready ? tr(a, "校准完成", "Calibration complete")
                         : tr(a, "请将设备平稳放在桌面上。", "Place the device on a flat, steady surface.");
    if (strcmp(lv_label_get_text(a->calibration_status), prompt) != 0)
        lv_label_set_text(a->calibration_status, prompt);
    lv_bar_set_value(a->calibration_progress,
                     a->imu_online ? (int32_t)a->attitude.still_samples : 0, LV_ANIM_OFF);
}

static bool flip_grid_frame(wp_app_t *a, unsigned int idx, uint64_t now)
{
    uint64_t timeline_elapsed = now >= a->timeline_start_ms ? now-a->timeline_start_ms : 0;
    uint64_t tick = (timeline_elapsed / 1000) * a->timeline_fps + (timeline_elapsed % 1000) * a->timeline_fps / 1000;
    if (a->time_frames && tick == a->last_timeline_tick) return true;
    unsigned sample = wp_grid_sample_index(idx,a->time_frames,a->timeline_fps,timeline_elapsed);
    if (sample == a->last_sample) {
        a->last_timeline_tick = tick;
        return true;
    }
    uint64_t t0 = wp_monotonic_us();
    int rc = wp_vdec_show_frame(a->vdec, sample);
    uint64_t dt_us = wp_monotonic_us() - t0;
    if (rc < 0)
        return false;

    a->last_sample = sample;
    a->last_timeline_tick = tick;
    float dt_ms = (float)dt_us / 1000.0f;
    a->dec_ms_avg = (a->dec_ms_avg > 0.0f) ? (a->dec_ms_avg * 0.8f + dt_ms * 0.2f) : dt_ms;
    a->fps_flips++;
    a->fps_last_flip_ms = now;
    if (a->fps_win_start_ms == 0)
        a->fps_win_start_ms = now;
    uint64_t elapsed = now - a->fps_win_start_ms;
    if (elapsed >= FPS_WINDOW_MS) {
        a->cur_fps = (float)a->fps_flips * 1000.0f / (float)elapsed;
        a->fps_flips = 0;
        a->fps_win_start_ms = now;
    }
    return true;
}

static void set_label_if_changed(lv_obj_t *label, const char *text)
{
    if (strcmp(lv_label_get_text(label), text) != 0)
        lv_label_set_text(label, text);
}

static void refresh_hud_ui(wp_app_t *a)
{
    if (!a->hud_visible || a->active_wp < 0 || a->active_wp >= a->library.count)
        return;
    uint64_t now = wp_monotonic_ms();
    if (a->fps_last_flip_ms > 0 && now - a->fps_last_flip_ms > 700) {
        a->cur_fps = 0.0f;
        a->fps_flips = 0;
        a->fps_win_start_ms = now;
    }

    const wp_entry_t *e = &a->library.items[a->active_wp];
    char buf[96];
    set_label_if_changed(a->hud_title, e->title);
    if (a->recenter_idx == 0)
        set_label_if_changed(a->hud_recenter, tr(a, "回正关闭", "Recenter off"));
    else {
        snprintf(buf, sizeof(buf), tr(a, "回正 %zu 档", "Recenter %zu"), a->recenter_idx);
        set_label_if_changed(a->hud_recenter, buf);
    }

    const char *imu_status = !a->imu_online ? tr(a, "   IMU 离线", "   IMU offline")
                             : !a->attitude.ready ? tr(a, "   校准中", "   Calibrating") : "";
    snprintf(buf, sizeof(buf), "%.0f FPS   %.1f ms   S%u%s",
             (double)a->cur_fps, (double)a->dec_ms_avg, a->sensitivity + 1, imu_status);
    set_label_if_changed(a->hud_imu, buf);
    set_label_if_changed(a->hud_help, a->imu_online
        ? tr(a, "1/2 调回正 · 长按换图\n3 归零 · 长按旋转    长按4 灵敏度",
                "1/2 Recenter speed · hold to switch\n3 Zero · hold to rotate    Hold 4 sensitivity")
        : tr(a, "1/2 手动视差 · 长按换图\n3 长按旋转    长按4 灵敏度",
                "1/2 Move view · hold to switch\nHold 3 to rotate    Hold 4 sensitivity"));
}

static void show_hud(wp_app_t *a, uint64_t now)
{
    a->hud_visible = true;
    a->hud_deadline_ms = now + HUD_AUTOHIDE_MS;
    wp_platform_set_surface(&a->platform, WP_UI_HUD);
    a->last_ui_refresh_ms = now;
    refresh_hud_ui(a);
}

static void hide_hud(wp_app_t *a)
{
    a->hud_visible = false;
    wp_platform_set_surface(&a->platform, WP_UI_NONE);
}

static int integer_sqrt(unsigned int n)
{
    unsigned int r = 1;
    while (r * r < n)
        r++;
    return (r * r == n) ? (int)r : 0;
}

static wp_options_t asset_defaults(const wp_entry_t *e)
{
    return *e->uuid ? e->defaults : (wp_options_t){1,1,e->landscape ? 90u : 0u};
}

static void save_pref(wp_app_t *a)
{
    if (!a->pref_dirty || a->active_wp < 0 || a->active_wp >= a->library.count)
        return;
    const wp_entry_t *e = &a->library.items[a->active_wp];
    char path[128], data[WP_PATH_MAX + 64];
    wp_options_t p = {a->recenter_idx, a->sensitivity, wp_vdec_angle(a->vdec)};
    int len = wp_options_encode(data,sizeof data,e->uuid,e->mp4_path,asset_defaults(e),p);
    if (len <= 0 || (size_t)len >= sizeof data ||
        !wp_pref_path(path,sizeof path,e->uuid,e->mp4_path) ||
        !epass_replace_file(path,data,(size_t)len))
        fprintf(stderr, "wallpaper: unable to save preferences\n");
    a->pref_dirty = false;
}

static bool display_sleeping(void)
{
    FILE *f = fopen("/sys/class/backlight/backlight/brightness", "r");
    if (!f) return false;
    int value;
    bool asleep = fscanf(f, "%d", &value) == 1 && value == 0;
    fclose(f);
    return asleep;
}

static bool open_wallpaper(wp_app_t *a, int index)
{
    if (index < 0 || index >= a->library.count)
        return false;
    const wp_entry_t *e = &a->library.items[index];

    if (e->video_only) return false;
    save_pref(a);
    wp_options_t p = wp_options_load(e->uuid,e->mp4_path,asset_defaults(e));
    unsigned speed = p.recenter, sensitivity = p.sensitivity;
    int initial_angle = p.preview_angle;
    if (wp_vdec_open(a->vdec, e->mp4_path, initial_angle,
                     *e->uuid ? wp_grid_sample_count(e->grid_nx,e->grid_ny,e->time_frames) : 0) < 0)
        return false;

    unsigned int total = wp_vdec_frame_count(a->vdec);
    a->time_frames = e->time_frames;
    a->timeline_fps = e->timeline_fps;
    if (a->time_frames) total /= a->time_frames;
    a->grid_nx = e->grid_nx;
    a->grid_ny = e->grid_ny;
    if (a->grid_nx <= 0 || a->grid_ny <= 0 ||
        (unsigned int)(a->grid_nx * a->grid_ny) != total) {
        int sq = integer_sqrt(total);
        if (sq > 0) {
            a->grid_nx = sq;
            a->grid_ny = sq;
        } else {
            a->grid_nx = (int)total;
            a->grid_ny = 1;
        }
    }
    a->center_idx = (e->center_idx >= 0 && (unsigned int)e->center_idx < total)
                        ? e->center_idx
                        : (a->grid_ny / 2) * a->grid_nx + (a->grid_nx / 2);
    a->max_tilt_deg = e->max_tilt_deg > 1.0f ? e->max_tilt_deg : 25.0f;

    a->cur_ix = a->center_idx % a->grid_nx;
    a->cur_iy = a->center_idx / a->grid_nx;
    a->active_wp = index;
    a->recenter_idx = speed;
    a->sensitivity = sensitivity;
    a->last_motion = wp_monotonic_ms();
    a->smooth_gx = 0.0f;
    a->smooth_gy = 0.0f;
    a->smooth_init = false;
    a->cur_fps = 0.0f;
    a->dec_ms_avg = 0.0f;
    a->fps_flips = 0;
    a->fps_win_start_ms = 0;
    a->fps_last_flip_ms = 0;
    if (a->attitude.ready)
        attitude_recenter(&a->attitude);

    uint64_t now = wp_monotonic_ms();
    a->timeline_start_ms = now;
    a->last_sample = UINT32_MAX;
    a->last_timeline_tick = UINT64_MAX;
    if (!flip_grid_frame(a, (unsigned int)a->center_idx, now)) {
        wp_vdec_close(a->vdec);
        return false;
    }
    a->state = APP_STATE_VIEW;
    hide_hud(a);
    return true;
}

static void enter_menu(wp_app_t *a)
{
    save_pref(a);
    wp_vdec_close(a->vdec);
    a->hud_visible = false;
    a->state = APP_STATE_MENU;
    wp_platform_set_surface(&a->platform, WP_UI_MENU);
    refresh_menu_ui(a);
}

static void scan_menu(wp_app_t *a)
{
    wp_id_t id = {0};
    char video[WP_PATH_MAX] = {0};
    if (a->selected >= 0 && a->selected < a->library.count) {
        strcpy(id,a->library.items[a->selected].uuid);
        strcpy(video,a->library.items[a->selected].mp4_path);
    }
    wp_library_scan(&a->library,&a->session);
    a->selected = wp_library_focus(&a->library,id,video);
    refresh_menu_ui(a);
}

static void show_apply(wp_app_t *a)
{
    if (!a->library.count || !*a->session.current) return;
    const wp_entry_t *e = &a->library.items[a->selected];
    if (!*e->uuid) return;
    a->confirm_apply = true;
    epass_key_indicator_clear(&a->indicator);
    epass_confirm_open(&a->confirm_ui,
                       tr(a, "设为桌面？", "Set wallpaper?"),
                       e->title,
                       tr(a, "取消", "Cancel"),
                       tr(a, "确认应用", "Apply"),
                       false, 0, 1);
}

static void open_menu_actions(wp_app_t *a, uint64_t now)
{
    (void)now;
    const char *items[4];
    int n = 0;
    if (a->library.count > 0) {
        const wp_entry_t *e = &a->library.items[a->selected];
        bool linked = *a->session.current && *e->uuid;
        if (!e->video_only) {
            a->menu_actions[n] = 1;
            items[n++] = tr(a, "预览视差", "Preview 3D");
        }
        if (linked) {
            a->menu_actions[n] = 2;
            items[n++] = tr(a, "设为桌面", "Set desktop");
        }
        a->menu_actions[n] = 3;
        items[n++] = tr(a, "刷新素材", "Rescan");
        a->menu_actions[n] = 0;
        items[n++] = tr(a, "返回", "Back");
        epass_key_indicator_clear(&a->indicator);
        epass_popup_menu_open(&a->menu_ui, e->title,
                              e->video_only ? tr(a, "普通视频", "Video wallpaper")
                                            : tr(a, "视差壁纸", "3D wallpaper"),
                              items, (size_t)n, 0, 0, 1);
    } else {
        a->menu_actions[0] = 3;
        items[0] = tr(a, "刷新素材", "Rescan");
        a->menu_actions[1] = 0;
        items[1] = tr(a, "返回", "Back");
        epass_key_indicator_clear(&a->indicator);
        epass_popup_menu_open(&a->menu_ui, tr(a, "壁纸管理", "Wallpapers"), NULL,
                              items, 2, 0, 0, 1);
    }
}

static void start_preview(wp_app_t *a, uint64_t now)
{
    if (a->motion_started) {
        if (!open_wallpaper(a,a->selected))
            lv_label_set_text(a->hint,tr(a,"无法预览，请检查素材","Cannot preview"));
        return;
    }
    a->motion_started = a->calibration_visible = true;
    a->calibration_opened_ms = a->next_imu_ms = now;
    lv_label_set_text(a->panel_title,tr(a,"姿态校准","Motion calibration"));
    lv_label_set_text(a->panel_keys,tr(a,"3 / 4 跳过","3 / 4 Skip"));
    lv_label_set_long_mode(a->calibration_status,LV_LABEL_LONG_WRAP);
    lv_obj_remove_flag(a->calibration_progress,LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(a->calibration_overlay,LV_OBJ_FLAG_HIDDEN);
    refresh_motion_status(a);
}

static void close_startup_calibration(wp_app_t *a)
{
    a->calibration_visible = false;
    lv_obj_add_flag(a->calibration_overlay, LV_OBJ_FLAG_HIDDEN);
    refresh_motion_status(a);
    /* Consume any keys held while the modal was active. */
    memset(a->holds, 0, sizeof(a->holds));
    if (!open_wallpaper(a,a->selected)) {
        if (a->direct_launch) {
            a->direct_launch = false;
            scan_menu(a);
        }
        lv_label_set_text(a->hint,tr(a,"无法预览，请检查素材","Cannot preview"));
    }
}

static void update_startup_calibration(wp_app_t *a, uint64_t now)
{
    if (!a->calibration_visible)
        return;
    if (!a->imu_online || !a->attitude.ready) {
        a->calibration_ready_ms = 0;
        return;
    }
    if (!a->calibration_ready_ms) {
        a->calibration_ready_ms = now;
        refresh_motion_status(a);
    }
    if (now - a->calibration_opened_ms >= CALIBRATION_MIN_VISIBLE_MS &&
        now - a->calibration_ready_ms >= 350)
        close_startup_calibration(a);
}

static void sample_imu(wp_app_t *a, uint64_t now)
{
    if (!a->imu_online) {
        if (now < a->next_probe_ms)
            return;
        a->next_probe_ms = now + RETRY_PROBE_MS;
        if (!imu_sensor_open(&a->sensor))
            return;
        attitude_reset(&a->attitude);
        a->prev_sample_ms = 0;
    }

    vec3_t raw_accel, raw_gyro;
    uint64_t begin = wp_monotonic_ms();
    if (!imu_sensor_read(&a->sensor, &raw_accel, &raw_gyro)) {
        imu_sensor_close(&a->sensor);
        a->imu_online = false;
        a->next_probe_ms = now + RETRY_PROBE_MS;
        return;
    }

    uint64_t sample = begin + (wp_monotonic_ms() - begin) / 2;
    float dt = a->prev_sample_ms ? (float)(sample - a->prev_sample_ms) / 1000.0f : 0.0f;
    a->prev_sample_ms = sample;
    a->imu_online = true;
    a->last_accel = sensor_to_board(raw_accel);
    if (fabsf(raw_gyro.x - a->attitude.bias.y) > 0.025f ||
        fabsf(raw_gyro.y + a->attitude.bias.x) > 0.025f ||
        fabsf(raw_gyro.z - a->attitude.bias.z) > 0.025f)
        a->last_motion = sample;
    if (a->calibration_skipped && !a->attitude.ready)
        attitude_start_uncalibrated(&a->attitude, a->last_accel);
    else
        attitude_update(&a->attitude, a->last_accel, sensor_to_board(raw_gyro), dt);
}

static void update_view_from_imu(wp_app_t *a, uint64_t now)
{
    if (!a->imu_online || !a->attitude.ready)
        return;

    float speed = wp_recenter_speed(a->recenter_idx);
    if (speed > 0.0f && a->last_recenter_ms > 0) {
        float rec_dt = (float)(now - a->last_recenter_ms) / 1000.0f;
        if (rec_dt > 0.1f)
            rec_dt = 0.1f;
        attitude_recenter_step(&a->attitude, speed, rec_dt);
    }
    a->last_recenter_ms = now;

    quat_t q = attitude_relative(&a->attitude);
    vec3_t eye = quat_rotate(quat_conjugate(q), (vec3_t){0, 0, 1});
    const wp_entry_t *e = &a->library.items[a->active_wp];
    unsigned angle = wp_vdec_angle(a->vdec) + (e->rotated_clockwise ? 90u : 0u);
    float raw_gx, raw_gy;
    wp_project(eye.x, eye.y, a->max_tilt_deg, angle, a->sensitivity, &raw_gx, &raw_gy);

    if (!a->smooth_init) {
        a->smooth_gx = raw_gx;
        a->smooth_gy = raw_gy;
        a->smooth_init = true;
    } else {
        a->smooth_gx += 0.40f * (raw_gx - a->smooth_gx);
        a->smooth_gy += 0.40f * (raw_gy - a->smooth_gy);
    }

    float fx = (a->smooth_gx + 1.0f) * 0.5f * (float)(a->grid_nx - 1);
    float fy = (a->smooth_gy + 1.0f) * 0.5f * (float)(a->grid_ny - 1);
    const float hyst = 0.18f;

    int ix = a->cur_ix;
    int iy = a->cur_iy;
    if (fabsf(fx - (float)ix) > 0.5f + hyst)
        ix = (int)lroundf(fx);
    if (fabsf(fy - (float)iy) > 0.5f + hyst)
        iy = (int)lroundf(fy);

    if (ix < 0) ix = 0;
    if (ix >= a->grid_nx) ix = a->grid_nx - 1;
    if (iy < 0) iy = 0;
    if (iy >= a->grid_ny) iy = a->grid_ny - 1;

    if ((ix != a->cur_ix || iy != a->cur_iy) &&
        (a->time_frames || flip_grid_frame(a, (unsigned int)(iy * a->grid_nx + ix), now))) {
        a->cur_ix = ix;
        a->cur_iy = iy;
    }
}

static void handle_short_key(wp_app_t *a, hal_key_t key, uint64_t now)
{
    if (a->calibration_visible) {
        if (key == HAL_KEY_3 || key == HAL_KEY_4) {
            if (!a->attitude.ready) {
                a->calibration_skipped = true;
                if (a->imu_online)
                    attitude_start_uncalibrated(&a->attitude, a->last_accel);
            }
            close_startup_calibration(a);
        }
        return;
    }
    if (a->state == APP_STATE_MENU) {
        if (key == HAL_KEY_3 && a->library.count > 0) {
            if (a->library.items[a->selected].video_only) show_apply(a);
            else start_preview(a, now);
        } else if (key == HAL_KEY_4) {
            stopping = 1;
        }
        return;
    }

    /* APP_STATE_VIEW */
    if (key == HAL_KEY_1) {
        if (!a->imu_online) {
            a->cur_ix = (a->cur_ix + a->grid_nx - 1) % a->grid_nx;
            flip_grid_frame(a, (unsigned int)(a->cur_iy * a->grid_nx + a->cur_ix), now);
        } else if (a->recenter_idx > 0) {
            a->recenter_idx--;
            a->pref_dirty = true;
            a->pref_due = now + 1200;
        }
        show_hud(a, now);
    } else if (key == HAL_KEY_2) {
        if (!a->imu_online) {
            a->cur_ix = (a->cur_ix + 1) % a->grid_nx;
            flip_grid_frame(a, (unsigned int)(a->cur_iy * a->grid_nx + a->cur_ix), now);
        } else if (a->recenter_idx + 1 < RECENTER_COUNT) {
            a->recenter_idx++;
            a->pref_dirty = true;
            a->pref_due = now + 1200;
        }
        show_hud(a, now);
    } else if (key == HAL_KEY_3) {
        if (a->attitude.ready) {
            attitude_recenter(&a->attitude);
            a->smooth_gx = 0.0f;
            a->smooth_gy = 0.0f;
        }
        if (a->hud_visible)
            hide_hud(a);
        else
            show_hud(a, now);
    } else if (key == HAL_KEY_4) {
        if (a->hud_visible) {
            hide_hud(a);
        } else if (a->direct_launch) {
            stopping = 1;
        } else {
            enter_menu(a);
        }
    }
}

static void handle_long_key(wp_app_t *a, hal_key_t key, uint64_t now)
{
    if (a->calibration_visible || a->confirm_apply || a->menu_ui.visible)
        return;
    if (a->state == APP_STATE_MENU) {
        if (key == HAL_KEY_3)
            open_menu_actions(a, now);
        return;
    }

    if (key == HAL_KEY_1 || key == HAL_KEY_2) {
        int next = wp_next_preview(&a->library,a->active_wp,key == HAL_KEY_1 ? -1 : 1);
        if (next == a->active_wp) return;
        a->selected = next;
        if (!open_wallpaper(a,next)) enter_menu(a);
    } else if (key == HAL_KEY_3) {
        int next_angle = (wp_vdec_angle(a->vdec) + 90) % 360;
        wp_vdec_set_rotation(a->vdec, next_angle);
        a->pref_dirty = true;
        a->pref_due = now + 1200;
        show_hud(a, now);
    } else if (key == HAL_KEY_4) {
        a->sensitivity = (a->sensitivity + 1) % 3;
        a->pref_dirty = true;
        a->pref_due = now + 1200;
        show_hud(a, now);
    }
}

static void menu_step(wp_app_t *a, int dir)
{
    if (a->library.count <= 0)
        return;
    a->selected = (a->selected + a->library.count + dir) % a->library.count;
    refresh_menu_ui(a);
}

static void process_keys(wp_app_t *a, uint64_t now)
{
    hal_input_event_t ev;
    while (!stopping && wp_platform_read_key(&a->platform, &ev)) {
        if (ev.key >= HAL_KEY_COUNT)
            continue;
        if (a->state == APP_STATE_MENU) {
            const char *short_act = ev.key == HAL_KEY_1 ? "上一项"
                                  : ev.key == HAL_KEY_2 ? "下一项"
                                  : ev.key == HAL_KEY_3 ? "确认"
                                                        : "返回";
            const char *long_act = NULL;
            if (a->confirm_ui.visible) {
                short_act = ev.key == HAL_KEY_1 ? "左侧选项"
                          : ev.key == HAL_KEY_2 ? "右侧选项"
                          : ev.key == HAL_KEY_3 ? "确认"
                                                : "取消";
            } else if (a->menu_ui.visible) {
                short_act = ev.key == HAL_KEY_1 ? "上一项"
                          : ev.key == HAL_KEY_2 ? "下一项"
                          : ev.key == HAL_KEY_3 ? "确认"
                                                : "关闭菜单";
            } else if (!a->calibration_visible) {
                if (ev.key == HAL_KEY_1 || ev.key == HAL_KEY_2)
                    long_act = "连续选择";
                else if (ev.key == HAL_KEY_3) {
                    short_act = a->library.count > 0 && a->library.items[a->selected].video_only
                                    ? "设为桌面"
                                    : "预览";
                    long_act = "壁纸操作";
                } else {
                    short_act = "退出";
                }
            }
            epass_key_indicator_event(&a->indicator, &ev, short_act, long_act, KEY_LONG_MS);
        }
        if (a->confirm_ui.visible) {
            epass_dialog_result_t r = epass_confirm_handle_event(&a->confirm_ui, &ev);
            if (r == EPASS_DIALOG_CONFIRM || r == EPASS_DIALOG_CANCEL) {
                a->confirm_apply = false;
                if (r == EPASS_DIALOG_CONFIRM) {
                    const wp_entry_t *e = &a->library.items[a->selected];
                    if (access(e->mp4_path, R_OK) != 0)
                        lv_label_set_text(a->hint, tr(a, "素材已移除，长按 3 刷新",
                                                      "Missing file. Hold 3 to scan"));
                    else if (!wp_session_apply(&a->session, e->uuid))
                        lv_label_set_text(a->hint, tr(a, "未能应用，请重试", "Failed to apply"));
                    else
                        stopping = 1;
                }
            }
            continue;
        }
        if (a->menu_ui.visible) {
            epass_dialog_result_t r = epass_popup_menu_handle_event(&a->menu_ui, &ev);
            if (r >= EPASS_DIALOG_ITEM_BASE) {
                int act = a->menu_actions[(int)r - EPASS_DIALOG_ITEM_BASE];
                if (act == 1)
                    start_preview(a, now);
                else if (act == 2)
                    show_apply(a);
                else if (act == 3)
                    scan_menu(a);
            }
            continue;
        }
        if (a->state == APP_STATE_MENU && !a->calibration_visible &&
            (ev.key == HAL_KEY_1 || ev.key == HAL_KEY_2)) {
            int dir = ev.key == HAL_KEY_1 ? -1 : 1;
            if (ev.pressed && !ev.repeat) {
                epass_adjust_begin(&a->nav_hold, dir, (uint32_t)now);
                menu_step(a, dir);
            } else if (!ev.pressed) {
                epass_adjust_end(&a->nav_hold, dir, (uint32_t)now);
            }
            continue;
        }
        key_hold_t *h = &a->holds[ev.key];
        if (ev.pressed) {
            if (!h->down) {
                h->down = true;
                h->long_fired = false;
                h->down_ms = now;
            }
        } else {
            if (h->down && !h->long_fired)
                handle_short_key(a, ev.key, now);
            h->down = false;
            h->long_fired = false;
        }
    }

    if (a->state == APP_STATE_MENU && !a->calibration_visible && !a->confirm_ui.visible &&
        !a->menu_ui.visible) {
        if (epass_adjust_poll_ex(&a->nav_hold, (uint32_t)now, EPASS_KEY_REPEAT_MS, NULL))
            menu_step(a, a->nav_hold.dir);
    }

    for (int k = 0; !stopping && k < HAL_KEY_COUNT; k++) {
        key_hold_t *h = &a->holds[k];
        if (h->down && !h->long_fired && (now - h->down_ms >= KEY_LONG_MS)) {
            h->long_fired = true;
            handle_long_key(a, (hal_key_t)k, now);
        }
    }
}

int main(int argc, char **argv)
{
    static wp_app_t app;
    app.recenter_idx = RECENTER_DEFAULT_IDX;
    app.active_wp = -1;

    signal(SIGINT, stop_signal);
    signal(SIGTERM, stop_signal);

    if (!wp_platform_init(&app.platform)) {
        fprintf(stderr, "wallpaper_3d: failed to initialize DRM/LVGL/input\n");
        return 1;
    }
    if (wp_vdec_init(&app.vdec, &app.platform.drm,
                     app.platform.width, app.platform.height) < 0) {
        wp_platform_destroy(&app.platform);
        return 1;
    }

    app.font_title = load_font_or_null(FONT_BODY_PATH, sy(&app, 22));
    app.font_body = load_font_or_null(FONT_BODY_PATH, sy(&app, 18));
    app.font_sub = load_font_or_null(FONT_BODY_PATH, sy(&app, 14));

    init_menu_ui(&app);
    init_hud_ui(&app);
    attitude_reset(&app.attitude);

    if (argc >= 2) {
        app.direct_launch = true;
        app.library.count = 1;
        memset(&app.library.items[0], 0, sizeof(app.library.items[0]));
        snprintf(app.library.items[0].title, WP_NAME_MAX, "%s", argv[1]);
        snprintf(app.library.items[0].mp4_path, WP_PATH_MAX, "%s", argv[1]);
        app.library.items[0].max_tilt_deg = 25.0f;
    } else {
        wp_session_read(&app.session);
        scan_menu(&app);
    }
    enter_menu(&app);
    if (app.direct_launch) start_preview(&app,wp_monotonic_ms());

    while (!stopping) {
        uint64_t now = wp_monotonic_ms();
        static uint64_t check_display;
        static bool asleep;
        if (now >= check_display) {
            check_display = now + 250;
            bool off = display_sleeping();
            if (asleep && !off) {
                app.prev_sample_ms = app.last_recenter_ms = 0;
                app.last_motion = now;
                app.smooth_init = false;
            }
            asleep = off;
        }
        if (app.pref_dirty && now >= app.pref_due) save_pref(&app);
        if (asleep) {
            hal_input_event_t ev;
            while (wp_platform_read_key(&app.platform, &ev)) {}
            memset(app.holds, 0, sizeof app.holds);
            usleep(50000);
            continue;
        }
        process_keys(&app, now);
        epass_popup_menu_tick(&app.menu_ui);
        epass_key_indicator_tick(&app.indicator);

        if (app.motion_started && now >= app.next_imu_ms) {
            bool idle = app.attitude.ready && now > app.last_motion + 1800;
            app.next_imu_ms = now + (idle ? 24 : IMU_INTERVAL_MS);
            sample_imu(&app, now);
            if (app.state == APP_STATE_VIEW)
                update_view_from_imu(&app, now);
        }

        if (app.state == APP_STATE_VIEW && app.time_frames &&
            !flip_grid_frame(&app,(unsigned)(app.cur_iy*app.grid_nx+app.cur_ix),wp_monotonic_ms())) {
            enter_menu(&app);
        }
        update_startup_calibration(&app, now);

        if (app.state == APP_STATE_MENU && now - app.last_ui_refresh_ms >= 80) {
            app.last_ui_refresh_ms = now;
            refresh_motion_status(&app);
        } else if (app.state == APP_STATE_VIEW && app.hud_visible) {
            if (now >= app.hud_deadline_ms) {
                hide_hud(&app);
            } else if (now - app.last_ui_refresh_ms >= 250) {
                app.last_ui_refresh_ms = now;
                refresh_hud_ui(&app);
            }
        }

        uint32_t wait = lv_timer_handler();
        uint64_t after_ui = wp_monotonic_ms();
        uint64_t to_imu = !app.motion_started ? 16 : app.next_imu_ms > after_ui ? app.next_imu_ms - after_ui : 0;
        if (wait > to_imu)
            wait = (uint32_t)to_imu;
        if (app.state == APP_STATE_VIEW && app.time_frames && app.timeline_fps) {
            uint32_t tick = 1000 / app.timeline_fps;
            if (!tick) tick = 1;
            if (wait > tick) wait = tick;
        }
        if (wait > 0)
            usleep(wait * 1000);
    }

    save_pref(&app);
    epass_key_indicator_deinit(&app.indicator);
    epass_popup_menu_deinit(&app.menu_ui);
    epass_confirm_deinit(&app.confirm_ui);
    wp_vdec_destroy(app.vdec);
    if (app.imu_online)
        imu_sensor_close(&app.sensor);
    wp_platform_destroy(&app.platform);
    return 0;
}
