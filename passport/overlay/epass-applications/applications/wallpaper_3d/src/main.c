#define _DEFAULT_SOURCE
#define _POSIX_C_SOURCE 200809L
#include "attitude.h"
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
    KEY_LONG_MS = 450,
    HUD_AUTOHIDE_MS = 4000,
    FPS_WINDOW_MS = 500,
    CALIBRATION_MIN_VISIBLE_MS = 400,
};

/* Mode index 0 = LOCKED (zero reference fixed); 1..5 = continuous SLERP recenter speeds. */
static const float RECENTER_SPEEDS[] = {0.0f, 0.25f, 0.45f, 0.75f, 1.2f, 2.0f};
enum {
    RECENTER_COUNT = sizeof(RECENTER_SPEEDS) / sizeof(RECENTER_SPEEDS[0]),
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
    lv_obj_t *title;
} menu_row_ui_t;

typedef struct {
    wp_platform_t platform;
    wp_library_t library;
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
    int cur_ix;
    int cur_iy;
    int grid_nx;
    int grid_ny;
    int center_idx;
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

static vec3_t sensor_to_board(vec3_t v)
{
    return (vec3_t){-v.y, v.x, v.z};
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
    lv_obj_set_style_bg_color(scr, lv_color_hex(0x181818), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);

    lv_obj_t *header = lv_obj_create(scr);
    lv_obj_remove_style_all(header);
    lv_obj_remove_flag(header, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(header, a->platform.width, sy(a, 48));
    lv_obj_set_style_bg_opa(header, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(header, lv_color_hex(0x101010), 0);

    a->menu_heading = make_label(header, pick_font(a->font_title), 0xffffff,
                                 sx(a, 14), sy(a, 6), sx(a, 204), sy(a, 36));
    lv_label_set_text(a->menu_heading, tr(a, "3D 壁纸", "3D WALLPAPER"));

    a->menu_imu_pill = make_label(header, pick_font(a->font_sub), 0xf4b942,
                                  sx(a, 224), sy(a, 14), sx(a, 120), sy(a, 24));
    lv_obj_set_style_text_align(a->menu_imu_pill, LV_TEXT_ALIGN_RIGHT, 0);

    for (int i = 0; i < MENU_ROWS; i++) {
        lv_obj_t *card = lv_obj_create(scr);
        lv_obj_remove_style_all(card);
        lv_obj_set_pos(card, sx(a, 10), sy(a, 64 + i * 42));
        lv_obj_set_size(card, sx(a, 336), sy(a, 37));
        lv_obj_set_style_radius(card, sx(a, 6), 0);
        lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(card, lv_color_hex(0x202020), 0);
        lv_obj_set_style_bg_color(card, lv_color_hex(0x292929), LV_STATE_FOCUSED);
        lv_obj_set_style_outline_width(card, sx(a, 2), LV_STATE_FOCUSED);
        lv_obj_set_style_outline_color(card, lv_color_hex(0x4ac9f0), LV_STATE_FOCUSED);
        lv_obj_set_style_outline_opa(card, LV_OPA_COVER, LV_STATE_FOCUSED);
        lv_obj_remove_flag(card, LV_OBJ_FLAG_SCROLLABLE);

        a->rows[i].card = card;
        a->rows[i].title = make_label(card, pick_font(a->font_body), 0xffffff,
                                      sx(a, 12), sy(a, 4), sx(a, 312), sy(a, 28));
    }

    a->menu_empty = make_label(scr, pick_font(a->font_body), 0xd4e2ee,
                               sx(a, 24), sy(a, 210), sx(a, 312), sy(a, 160));
    lv_label_set_long_mode(a->menu_empty, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(a->menu_empty, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(a->menu_empty,
                      tr(a,
                         "未在 SD 卡发现壁纸\n请将壁纸目录放到 /sd/wallpaper/\n\n长按确认键重新扫描",
                         "No wallpapers found in /sd/wallpaper\n\nLong-press Key3 to rescan"));

    lv_obj_t *footer = make_label(scr, pick_font(a->font_sub), 0x9ea8b8,
                                  sx(a, 14), sy(a, 602), sx(a, 332), sy(a, 26));
    lv_label_set_text(footer, tr(a, "1/2 选择    3 打开    4 退出",
                                     "1/2 Select    3 Open    4 Exit"));

    a->calibration_overlay = lv_obj_create(scr);
    lv_obj_set_size(a->calibration_overlay, a->platform.width, a->platform.height);
    lv_obj_set_style_bg_color(a->calibration_overlay, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(a->calibration_overlay, LV_OPA_70, 0);
    lv_obj_set_style_border_width(a->calibration_overlay, 0, 0);
    lv_obj_set_style_pad_all(a->calibration_overlay, 0, 0);
    lv_obj_set_style_radius(a->calibration_overlay, 0, 0);
    lv_obj_remove_flag(a->calibration_overlay, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *panel = lv_obj_create(a->calibration_overlay);
    lv_obj_set_size(panel, sx(a, 304), sy(a, 174));
    lv_obj_align(panel, LV_ALIGN_BOTTOM_MID, 0, -sy(a, 16));
    lv_obj_set_style_bg_color(panel, lv_color_hex(0x202020), 0);
    lv_obj_set_style_bg_opa(panel, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(panel, lv_color_hex(0x414141), 0);
    lv_obj_set_style_border_width(panel, 1, 0);
    lv_obj_set_style_radius(panel, 12, 0);
    lv_obj_set_style_pad_all(panel, 0, 0);
    lv_obj_remove_flag(panel, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *title = make_label(panel, pick_font(a->font_title), 0xe8f1f8,
                                  sx(a, 18), sy(a, 17), sx(a, 266), sy(a, 32));
    lv_label_set_text(title, tr(a, "姿态校准", "Motion calibration"));
    a->calibration_status = make_label(panel, pick_font(a->font_body), 0xd4e2ee,
                                      sx(a, 18), sy(a, 59), sx(a, 266), sy(a, 48));
    lv_label_set_long_mode(a->calibration_status, LV_LABEL_LONG_WRAP);
    a->calibration_progress = lv_bar_create(panel);
    lv_obj_set_pos(a->calibration_progress, sx(a, 18), sy(a, 114));
    lv_obj_set_size(a->calibration_progress, sx(a, 266), sy(a, 5));
    lv_bar_set_range(a->calibration_progress, 0, IMU_CALIBRATION_SAMPLES);
    lv_obj_set_style_bg_color(a->calibration_progress, lv_color_hex(0x414141), LV_PART_MAIN);
    lv_obj_set_style_bg_color(a->calibration_progress, lv_color_hex(0x4ac9f0), LV_PART_INDICATOR);

    lv_obj_t *skip = make_label(panel, pick_font(a->font_sub), 0x8ea7be,
                                sx(a, 18), sy(a, 134), sx(a, 266), sy(a, 24));
    lv_obj_set_style_text_align(skip, LV_TEXT_ALIGN_RIGHT, 0);
    lv_label_set_text(skip, tr(a, "3 / 4 跳过", "3 / 4 Skip"));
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
    if (a->library.count <= 0) {
        lv_obj_remove_flag(a->menu_empty, LV_OBJ_FLAG_HIDDEN);
        for (int i = 0; i < MENU_ROWS; i++)
            lv_obj_add_flag(a->rows[i].card, LV_OBJ_FLAG_HIDDEN);
        return;
    }

    lv_obj_add_flag(a->menu_empty, LV_OBJ_FLAG_HIDDEN);
    int page_start = (a->selected / MENU_ROWS) * MENU_ROWS;
    for (int i = 0; i < MENU_ROWS; i++) {
        int idx = page_start + i;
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
    }
}

static void refresh_motion_status(wp_app_t *a)
{
    const char *status = !a->imu_online ? tr(a, "IMU 离线", "IMU OFFLINE")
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
    uint64_t t0 = wp_monotonic_us();
    int rc = wp_vdec_show_frame(a->vdec, idx);
    uint64_t dt_us = wp_monotonic_us() - t0;
    if (rc < 0)
        return false;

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
    snprintf(buf, sizeof(buf), "%.0f FPS   %.1f ms%s",
             (double)a->cur_fps, (double)a->dec_ms_avg, imu_status);
    set_label_if_changed(a->hud_imu, buf);
    set_label_if_changed(a->hud_help, a->imu_online
        ? tr(a, "1/2 调回正 · 长按换图\n3 归零 · 长按旋转    4 关闭信息",
                "1/2 Recenter speed · hold to switch\n3 Zero · hold to rotate    4 Close")
        : tr(a, "1/2 手动视差 · 长按换图\n3 长按旋转    4 关闭信息",
                "1/2 Move view · hold to switch\nHold 3 to rotate    4 Close"));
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

static bool open_wallpaper(wp_app_t *a, int index)
{
    if (index < 0 || index >= a->library.count)
        return false;
    const wp_entry_t *e = &a->library.items[index];

    int initial_angle = e->landscape ? 90 : 0;
    if (wp_vdec_open(a->vdec, e->mp4_path, initial_angle) < 0)
        return false;

    unsigned int total = wp_vdec_frame_count(a->vdec);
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
    flip_grid_frame(a, (unsigned int)a->center_idx, now);
    a->state = APP_STATE_VIEW;
    hide_hud(a);
    return true;
}

static void enter_menu(wp_app_t *a)
{
    wp_vdec_close(a->vdec);
    a->hud_visible = false;
    a->state = APP_STATE_MENU;
    wp_platform_set_surface(&a->platform, WP_UI_MENU);
    refresh_menu_ui(a);
}

static void close_startup_calibration(wp_app_t *a)
{
    a->calibration_visible = false;
    lv_obj_add_flag(a->calibration_overlay, LV_OBJ_FLAG_HIDDEN);
    refresh_motion_status(a);
    /* Consume any keys held while the modal was active. */
    memset(a->holds, 0, sizeof(a->holds));
    if (a->direct_launch && !open_wallpaper(a, 0)) {
        a->direct_launch = false;
        wp_library_scan(&a->library);
        refresh_menu_ui(a);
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
    if (a->calibration_skipped && !a->attitude.ready)
        attitude_start_uncalibrated(&a->attitude, a->last_accel);
    else
        attitude_update(&a->attitude, a->last_accel, sensor_to_board(raw_gyro), dt);
}

static void update_view_from_imu(wp_app_t *a, uint64_t now)
{
    if (!a->imu_online || !a->attitude.ready)
        return;

    float speed = RECENTER_SPEEDS[a->recenter_idx];
    if (speed > 0.0f && a->last_recenter_ms > 0) {
        float rec_dt = (float)(now - a->last_recenter_ms) / 1000.0f;
        if (rec_dt > 0.1f)
            rec_dt = 0.1f;
        attitude_recenter_step(&a->attitude, speed, rec_dt);
    }
    a->last_recenter_ms = now;

    quat_t q = attitude_relative(&a->attitude);
    vec3_t eye = quat_rotate(quat_conjugate(q), (vec3_t){0, 0, 1});
    float norm_scale = sinf(a->max_tilt_deg * (float)M_PI / 180.0f);
    if (norm_scale < 0.05f)
        norm_scale = 0.05f;

    int angle = wp_vdec_angle(a->vdec);
    float raw_gx, raw_gy;
    switch (angle) {
    case 90:
        raw_gx = -eye.y / norm_scale;
        raw_gy = -eye.x / norm_scale;
        break;
    case 180:
        raw_gx = -eye.x / norm_scale;
        raw_gy = eye.y / norm_scale;
        break;
    case 270:
        raw_gx = eye.y / norm_scale;
        raw_gy = eye.x / norm_scale;
        break;
    default:
        raw_gx = eye.x / norm_scale;
        raw_gy = -eye.y / norm_scale;
        break;
    }

    raw_gx = fmaxf(-1.0f, fminf(1.0f, raw_gx));
    raw_gy = fmaxf(-1.0f, fminf(1.0f, raw_gy));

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
        flip_grid_frame(a, (unsigned int)(iy * a->grid_nx + ix), now)) {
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
        if (key == HAL_KEY_1 && a->library.count > 0) {
            a->selected = (a->selected + a->library.count - 1) % a->library.count;
            refresh_menu_ui(a);
        } else if (key == HAL_KEY_2 && a->library.count > 0) {
            a->selected = (a->selected + 1) % a->library.count;
            refresh_menu_ui(a);
        } else if (key == HAL_KEY_3 && a->library.count > 0) {
            open_wallpaper(a, a->selected);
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
        }
        show_hud(a, now);
    } else if (key == HAL_KEY_2) {
        if (!a->imu_online) {
            a->cur_ix = (a->cur_ix + 1) % a->grid_nx;
            flip_grid_frame(a, (unsigned int)(a->cur_iy * a->grid_nx + a->cur_ix), now);
        } else if (a->recenter_idx + 1 < RECENTER_COUNT) {
            a->recenter_idx++;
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
    if (a->calibration_visible)
        return;
    if (a->state == APP_STATE_MENU) {
        if (key == HAL_KEY_3) {
            wp_library_scan(&a->library);
            if (a->selected >= a->library.count)
                a->selected = a->library.count > 0 ? a->library.count - 1 : 0;
            refresh_menu_ui(a);
        }
        return;
    }

    if (key == HAL_KEY_1 && a->library.count > 1) {
        int next = (a->active_wp + a->library.count - 1) % a->library.count;
        a->selected = next;
        open_wallpaper(a, next);
    } else if (key == HAL_KEY_2 && a->library.count > 1) {
        int next = (a->active_wp + 1) % a->library.count;
        a->selected = next;
        open_wallpaper(a, next);
    } else if (key == HAL_KEY_3) {
        int next_angle = (wp_vdec_angle(a->vdec) + 90) % 360;
        wp_vdec_set_rotation(a->vdec, next_angle);
        show_hud(a, now);
    }
}

static void process_keys(wp_app_t *a, uint64_t now)
{
    hal_input_event_t ev;
    while (wp_platform_read_key(&a->platform, &ev)) {
        if (ev.key >= HAL_KEY_COUNT)
            continue;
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

    for (int k = 0; k < HAL_KEY_COUNT; k++) {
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

    app.font_title = load_font_or_null(FONT_BODY_PATH, sy(&app, 26));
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
        wp_library_scan(&app.library);
    }
    app.calibration_visible = true;
    enter_menu(&app);
    app.calibration_opened_ms = wp_monotonic_ms();
    sample_imu(&app, app.calibration_opened_ms);
    app.next_imu_ms = app.calibration_opened_ms + IMU_INTERVAL_MS;
    refresh_motion_status(&app);

    while (!stopping) {
        uint64_t now = wp_monotonic_ms();
        process_keys(&app, now);

        if (now >= app.next_imu_ms) {
            app.next_imu_ms = now + IMU_INTERVAL_MS;
            sample_imu(&app, now);
            if (app.state == APP_STATE_VIEW)
                update_view_from_imu(&app, now);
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
        uint64_t to_imu = app.next_imu_ms > after_ui ? app.next_imu_ms - after_ui : 0;
        if (wait > to_imu)
            wait = (uint32_t)to_imu;
        if (wait > 0)
            usleep(wait * 1000);
    }

    wp_vdec_destroy(app.vdec);
    if (app.imu_online)
        imu_sensor_close(&app.sensor);
    wp_platform_destroy(&app.platform);
    return 0;
}
