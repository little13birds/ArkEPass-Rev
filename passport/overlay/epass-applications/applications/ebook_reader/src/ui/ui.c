#define _POSIX_C_SOURCE 200809L

#include "ui.h"
#include "../engine/engine.h"
#include "../state.h"

#include "epass_dialogs.h"
#include "epass_editor.h"
#include "epass_key_indicator.h"
#include "epass_picker.h"
#include "epass_browse_view.h"
#include "epass_browse_model.h"
#include "epass_storage.h"
#include "epass_widgets.h"
#include "epass_catalog.h"
#include "epass_adjust.h"
#include "epass_timeline.h"

#include <limits.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

/* LVGL does not export this helper through lvgl.h (see upstream image_viewer). */
#include <src/misc/cache/instance/lv_image_cache.h>

#ifndef FONT_BODY_PATH
#ifdef FONT_REGISTRY_DIR
#define FONT_BODY_PATH FONT_REGISTRY_DIR "/SourceHanSansSC-Regular.otf"
#else
#define FONT_BODY_PATH "/usr/share/fonts/epass/SourceHanSansSC-Regular.otf"
#endif
#endif

#define EBOOK_PAGE_REPEAT_MS 300u
#define EBOOK_TOAST_MS 1800u
#define EBOOK_LOADING_DOT_MS 320u
#define EBOOK_LOADING_DOTS 4u
#define EBOOK_AUTOSAVE_DEBOUNCE_MS 1500u

enum {
    HOME_LIBRARY,
    HOME_RECENT,
    HOME_LAST,
    HOME_SETTINGS,
    HOME_COUNT
};

typedef enum {
    VIEW_HOME = 0,
    VIEW_LIBRARY,
    VIEW_RECENT,
    VIEW_SETTINGS,
    VIEW_READER,
    VIEW_TOC,
    VIEW_BOOKMARKS
} ebook_view_t;

typedef enum {
    NAV_HIDDEN = 0,
    NAV_CONSOLE,
    NAV_PROGRESS_EDIT
} ebook_nav_mode_t;

enum {
    NAV_BTN_PROGRESS = 0,
    NAV_BTN_TOC,
    NAV_BTN_BOOKMARKS,
    NAV_BTN_IMAGE,
    NAV_BTN_SETTINGS,
    NAV_BTN_DETAILS,
    NAV_BTN_COUNT
};

enum { SET_FONT, SET_THEME, SET_BRIGHTNESS, SET_RESUME, SET_COUNT };

enum {
    POPUP_BOOK_LIST = 1,
    POPUP_READER,
    POPUP_BOOKMARKS,
    POPUP_QUICK,
    POPUP_IMAGE_LIST
};

enum { CONFIRM_DELETE_BOOKMARK = 1 };

enum {
    PROMPT_NONE = 0,
    PROMPT_SETTING,
    PROMPT_RESUME,
    PROMPT_JUMP
};

struct ebook_ui {
    ebook_platform_t *platform;
    int width, height;
    int status_h, reader_w, reader_h;
    bool zh;

    lv_font_t *font, *mini, *title_font;
    lv_font_t *font_small16, *font_large26;
    const lv_font_t *body, *small, *title;

    ebook_prefs_t prefs;
    epass_browse_model_t browse_model;
    bool scan_failed;
    ebook_recent_list_t recent;
    ebook_view_t view;
    ebook_view_t reader_return;
    ebook_view_t settings_return;
    size_t selected;
    size_t reader_return_row;

    lv_obj_t *home, *tiles[HOME_COUNT], *home_status;
    unsigned tile;

    epass_picker_t picker;
    epass_browse_view_t browse;
    lv_obj_t *option_values[SET_COUNT];

    lv_obj_t *prompt, *prompt_title, *prompt_value, *prompt_desc;
    epass_editor_t editor;
    int prompt_kind;
    int editing_option;

    char pending_path[PATH_MAX];
    ebook_view_t pending_return;
    size_t pending_row;
    bool pending_external;
    unsigned pending_page, pending_pages, pending_percent;

    ebook_engine_t *engine;
    lv_obj_t *reader_root, *reader_image, *reader_title, *reader_count, *reader_progress;
    lv_obj_t *placeholder, *placeholder_icon, *placeholder_label, *placeholder_bar;
    lv_obj_t *placeholder_hint;
    lv_obj_t *reader_toast, *reader_toast_label;
    uint32_t toast_until;
    uint16_t *pixels;
    size_t pixel_count;
    lv_image_dsc_t page_dsc[2];
    int dsc_current, dsc_next;
    char reader_path[PATH_MAX];
    bool reader_external;
    size_t reader_pages, reader_current;
    ebook_progress_t progress;
    ebook_book_id_t book_id;

    /* Navigator v4: bottom control console and progress-edit cursor. */
    ebook_nav_mode_t nav_mode;
    unsigned nav_focus;
    bool reader_enter_down, reader_enter_long_fired;
    uint32_t reader_enter_down_at;
    bool reader_quick_swallow_release;
    epass_adjust_t nav_adjust;
    epass_timeline_t nav_timeline;
    size_t nav_preview_page;
    lv_obj_t *nav_root, *nav_current_page, *nav_current_pct;
    lv_obj_t *nav_bar, *nav_cursor_page;
    lv_obj_t *nav_buttons[6];
    bool image_view_open;
    lv_obj_t *image_view_root, *image_view_image;
    lv_image_dsc_t image_view_dsc;
    uint16_t *image_view_pixels;
    size_t image_view_pixel_count;

    /* One UI-owned render worker; only this worker calls render_page. */
    pthread_t render_thread;
    pthread_mutex_t render_mu;
    pthread_cond_t render_cv;
    bool render_worker_ready, render_stop, render_has_job, render_done;
    uint32_t render_job_seq, render_request_seq, render_done_seq;
    ebook_result_t render_done_result;
    ebook_style_t render_style, render_rollback_style;
    char render_style_location[EBOOK_LOCATION_MAX];
    size_t render_style_old_page;
    bool render_style_have_location;
    size_t style_done_pages, style_done_current;
    bool style_done_ok, style_rollback_ok;
    ebook_engine_t *render_engine;
    uint16_t *render_pixels;
    size_t render_capacity;
    atomic_uint render_progress;
    bool page_pending, page_failed;
    bool leave_after_render;
    uint32_t loading_dots_at;
    unsigned loading_dots, shown_progress;

    /* Async book open: the worker creates the engine, restores the reading
     * location and returns it through open_done_* before the UI touches it. */
    int render_job_kind; /* 0 = page render, 1 = open */
    bool open_pending;
    char open_path[PATH_MAX];
    ebook_style_t open_style;
    ebook_view_t open_return;
    size_t open_return_row;
    bool open_external, open_resume, open_have_progress;
    ebook_book_id_t open_id;
    ebook_progress_t open_progress;
    uint16_t *open_pixels;
    size_t open_pixel_count;
    ebook_engine_t *open_done_engine;
    size_t open_done_pages, open_done_current;
    ebook_progress_t open_done_progress;

    /* One queued progress snapshot; the writer always serialises newest. */
    pthread_t save_thread;
    pthread_mutex_t save_mu;
    pthread_cond_t save_cv;
    bool save_worker_ready, save_stop, save_busy, save_has_job;
    char save_path[PATH_MAX];
    ebook_progress_t save_progress;
    uint64_t save_pending_seq, save_running_seq, save_done_seq;
    bool save_last_ok;
    bool progress_dirty;
    uint32_t progress_dirty_at;

    bool enter_down, enter_long_fired;
    uint32_t enter_down_at;
    hal_key_t page_held;
    uint32_t page_repeat_at;

    epass_popup_menu_t popup;
    epass_confirm_t confirm;
    epass_details_t details;
    epass_key_indicator_t indicator;

    bool should_exit;
    char row_buf[256];
};

static void show_home(ebook_ui_t *ui);
static void show_reader(ebook_ui_t *ui);
static void enter_picker(ebook_ui_t *ui, ebook_view_t view);
static void refresh_picker(ebook_ui_t *ui);
static void hide_prompt(ebook_ui_t *ui);
static void open_book_now(ebook_ui_t *ui, const char *path, ebook_view_t return_view,
                          size_t return_row, bool external, bool resume);
static bool save_reader_progress(ebook_ui_t *ui);
static void leave_reader(ebook_ui_t *ui);
static void reader_request_page(ebook_ui_t *ui, size_t page);
static bool request_reader_style(ebook_ui_t *ui, const ebook_style_t *old_style);
static void handle_popup_result(ebook_ui_t *ui, epass_dialog_result_t result);
static void handle_confirm_result(ebook_ui_t *ui, epass_dialog_result_t result);
static void handle_prompt_event(ebook_ui_t *ui, const hal_input_event_t *event);
static void toast_show(ebook_ui_t *ui, const char *text);
static void poll_loading(ebook_ui_t *ui, uint32_t now);
static void reader_poll_ready(ebook_ui_t *ui);
static void nav_refresh_actual(ebook_ui_t *ui);
static void report_open_error(ebook_ui_t *ui, ebook_result_t error);

static const char *tr(const ebook_ui_t *ui, const char *zh, const char *en)
{
    return ui->zh ? zh : en;
}

static void hide(lv_obj_t *obj, bool hidden)
{
    if (!obj)
        return;
    if (hidden)
        lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
    else
        lv_obj_remove_flag(obj, LV_OBJ_FLAG_HIDDEN);
}

static void reset_input(ebook_ui_t *ui)
{
    ui->enter_down = false;
    ui->enter_long_fired = false;
    ui->page_held = HAL_KEY_COUNT;
    epass_key_indicator_clear(&ui->indicator);
}

static void feedback(ebook_ui_t *ui, const hal_input_event_t *event,
                     const char *short_action, const char *long_action)
{
    if (ui->zh)
        epass_key_indicator_event(&ui->indicator, event, short_action, long_action,
                                  EPASS_KEY_HOLD_MS);
}

static void reader_palette(ebook_theme_t theme, uint32_t *bg, uint32_t *fg, uint32_t *muted,
                           uint32_t *icon_bg, uint32_t *bar_bg)
{
    switch (theme) {
    case EBOOK_THEME_NIGHT:
        *bg = 0x101010;
        *fg = 0xd0d0d0;
        *muted = 0x9aa4b0;
        *icon_bg = 0x1c1f24;
        *bar_bg = 0x354150;
        break;
    case EBOOK_THEME_EYE:
        *bg = 0xc7d9b0;
        *fg = 0x23351f;
        *muted = 0x5f7058;
        *icon_bg = 0xb7c9a0;
        *bar_bg = 0xa8b991;
        break;
    default:
        *bg = 0xf8f4e8;
        *fg = 0x202020;
        *muted = 0x7a776e;
        *icon_bg = 0xebe4d5;
        *bar_bg = 0xd8d1c2;
        break;
    }
}

static ebook_style_t make_style(const ebook_ui_t *ui)
{
    uint32_t bg, fg, muted, icon_bg, bar_bg;
    reader_palette((ebook_theme_t)ui->prefs.theme, &bg, &fg, &muted, &icon_bg, &bar_bg);
    ebook_style_t style;
    memset(&style, 0, sizeof style);
    style.width = ui->reader_w;
    style.height = ui->reader_h;
    unsigned font_px = ebook_pref_font_px(&ui->prefs) * (unsigned)ui->height / 640u;
    if (font_px < 8u)
        font_px = 8u;
    style.font_px = (int)font_px;
    style.text_color = fg;
    style.background_color = bg;
    return style;
}

static const char *format_from_name(const char *name)
{
    const char *dot = name ? strrchr(name, '.') : NULL;
    return dot && !strcasecmp(dot, ".epub") ? "EPUB" : "TXT";
}

static void display_name(const char *name, char *out, size_t capacity)
{
    if (!out || !capacity)
        return;
    snprintf(out, capacity, "%s", name ? name : "");
    char *dot = strrchr(out, '.');
    if (dot && dot != out)
        *dot = 0;
    if (!out[0])
        snprintf(out, capacity, "%s", name ? name : "");
}

static bool book_path_from_name(const char *name, char *out, size_t capacity)
{
    if (!name || !out || !capacity)
        return false;
    int n = snprintf(out, capacity, EBOOK_DIR "/%s", name);
    return n > 0 && (size_t)n < capacity;
}

static bool ebook_row_is_dir(const ebook_ui_t *ui, size_t row)
{
    return ui->browse_model.dir_flags && row < ui->browse_model.files.count && ui->browse_model.dir_flags[row];
}

/* Rows are derived from the catalog: names are root-relative book paths,
 * directory rows end in '/' and are kept in their own flag array. */
static bool ebook_view_enter(ebook_ui_t *ui, const char *dir_rel)
{
    return epass_browse_model_enter(&ui->browse_model, dir_rel, &ui->selected);
}

static bool ebook_view_up(ebook_ui_t *ui)
{
    return epass_browse_model_up(&ui->browse_model, &ui->selected);
}

static const char *setting_name(const ebook_ui_t *ui, int index)
{
    static const char *const zh[] = {"字号", "主题", "亮度", "续读方式"};
    static const char *const en[] = {"Font size", "Theme", "Brightness", "Resume"};
    if (index < 0 || index >= SET_COUNT)
        return "";
    return ui->zh ? zh[index] : en[index];
}

static const char *setting_help(const ebook_ui_t *ui, int index)
{
    static const char *const zh[] = {
        "正文大小，修改后保持当前阅读位置", "阅读页配色，不改变应用菜单",
        "调整背光亮度（1–9）", "再次打开书时如何处理上次进度"
    };
    static const char *const en[] = {
        "Text size; keeps your place when it changes", "Page colors; menus keep the dark theme",
        "Backlight level, 1 to 9", "How to handle saved progress when reopening a book"
    };
    if (index < 0 || index >= SET_COUNT)
        return "";
    return ui->zh ? zh[index] : en[index];
}

static void setting_value(const ebook_ui_t *ui, int option, int value, char *out, size_t capacity)
{
    static const char *const theme_zh[] = {"白昼", "夜间", "护眼"};
    static const char *const theme_en[] = {"Day", "Night", "Eye care"};
    static const char *const resume_zh[] = {"打开时询问", "自动续读", "从头开始"};
    static const char *const resume_en[] = {"Ask", "Auto resume", "Start over"};
    switch (option) {
    case SET_FONT:
        snprintf(out, capacity, "%u px", ebook_font_px_for_index(value));
        break;
    case SET_THEME:
        snprintf(out, capacity, "%s", ui->zh ? theme_zh[value < 0 || value > 2 ? 0 : value]
                                               : theme_en[value < 0 || value > 2 ? 0 : value]);
        break;
    case SET_BRIGHTNESS:
        snprintf(out, capacity, "%d / 9", value);
        break;
    case SET_RESUME:
        snprintf(out, capacity, "%s", ui->zh ? resume_zh[value < 0 || value > 2 ? 0 : value]
                                               : resume_en[value < 0 || value > 2 ? 0 : value]);
        break;
    default:
        if (capacity)
            out[0] = 0;
        break;
    }
}

static int setting_current(const ebook_ui_t *ui, int option)
{
    switch (option) {
    case SET_FONT: return ui->prefs.font_index;
    case SET_THEME: return ui->prefs.theme;
    case SET_BRIGHTNESS: return ui->prefs.brightness;
    case SET_RESUME: return ui->prefs.resume;
    default: return 0;
    }
}

/* ---------- home and shared vector icons ---------- */

static void icon_box(lv_layer_t *layer, int x, int y, int w, int h, int r, int scale,
                     lv_color_t color)
{
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_color = color;
    d.bg_opa = LV_OPA_COVER;
    d.radius = r * scale;
    lv_area_t area = {x, y, x + w * scale - 1, y + h * scale - 1};
    lv_draw_rect(layer, &d, &area);
}

static void draw_home_icon(lv_event_t *event)
{
    lv_obj_t *tile = lv_event_get_target(event);
    lv_layer_t *layer = lv_event_get_layer(event);
    unsigned id = (unsigned)(uintptr_t)lv_event_get_user_data(event);
    lv_area_t area;
    lv_obj_get_coords(tile, &area);
    int k = LV_MAX(1, (lv_area_get_width(&area) + 76) / 153);
    int x = (area.x1 + area.x2) / 2, y = area.y1 + 54 * k;
    lv_color_t ink = lv_color_hex(0x9bc8ff);
    lv_color_t bg = lv_obj_get_style_bg_color(tile, LV_PART_MAIN);
    if (id == HOME_LIBRARY) {
        icon_box(layer, x - 24 * k, y - 19 * k, 48, 38, 5, k, ink);
        icon_box(layer, x - 20 * k, y - 15 * k, 19, 30, 2, k, bg);
        icon_box(layer, x + 2 * k, y - 15 * k, 18, 30, 2, k, bg);
        icon_box(layer, x - 19 * k, y - 5 * k, 38, 2, 1, k, ink);
        icon_box(layer, x - 19 * k, y + 5 * k, 38, 2, 1, k, ink);
    } else if (id == HOME_RECENT) {
        for (int j = -1; j <= 1; ++j) {
            int cy = y + 15 * j * k;
            icon_box(layer, x - 22 * k, cy - 3 * k, 7, 7, 3, k, ink);
            icon_box(layer, x - 9 * k, cy - 2 * k, 31, 5, 2, k, ink);
        }
    } else if (id == HOME_LAST) {
        icon_box(layer, x - 15 * k, y - 23 * k, 30, 45, 4, k, ink);
        lv_draw_triangle_dsc_t notch;
        lv_draw_triangle_dsc_init(&notch);
        notch.color = bg;
        notch.opa = LV_OPA_COVER;
        notch.p[0] = (lv_point_precise_t){x - 15 * k, y + 22 * k};
        notch.p[1] = (lv_point_precise_t){x + 15 * k, y + 22 * k};
        notch.p[2] = (lv_point_precise_t){x, y + 8 * k};
        lv_draw_triangle(layer, &notch);
        icon_box(layer, x - 5 * k, y - 12 * k, 10, 16, 2, k, bg);
    } else {
        for (int j = -1; j <= 1; ++j) {
            int cy = y + 15 * j * k;
            icon_box(layer, x - 22 * k, cy - 2 * k, 44, 5, 2, k, ink);
            int knob = x + (j == -1 ? -11 : j == 0 ? 9 : -3) * k;
            icon_box(layer, knob - 4 * k, cy - 5 * k, 10, 11, 5, k, bg);
        }
    }
}

static void draw_placeholder_icon(lv_event_t *event)
{
    lv_obj_t *obj = lv_event_get_target(event);
    lv_layer_t *layer = lv_event_get_layer(event);
    lv_area_t area;
    lv_obj_get_coords(obj, &area);
    int width = lv_area_get_width(&area);
    int k = LV_MAX(1, (width + 44) / 88);
    int cx = (area.x1 + area.x2) / 2, cy = (area.y1 + area.y2) / 2;
    lv_color_t fg = lv_obj_get_style_text_color(obj, LV_PART_MAIN);
    lv_color_t bg = lv_obj_get_style_bg_color(obj, LV_PART_MAIN);
    icon_box(layer, cx - 19 * k, cy - 26 * k, 38, 52, 4, k, fg);
    icon_box(layer, cx - 15 * k, cy - 22 * k, 30, 44, 2, k, bg);
    for (int j = -1; j <= 1; ++j)
        icon_box(layer, cx - 11 * k, cy + (9 * j - 2) * k, 22, 4, 2, k, fg);
}

static void focus_tile(ebook_ui_t *ui)
{
    for (unsigned i = 0; i < HOME_COUNT; ++i) {
        bool selected = ui->tile == i;
        lv_obj_set_style_bg_color(ui->tiles[i],
                                  lv_color_hex(selected ? EPASS_COL_TILE_FOCUS : EPASS_COL_TILE),
                                  0);
        lv_obj_set_style_border_width(ui->tiles[i], selected ? 2 : 0, 0);
    }
}

static void home_default_status(ebook_ui_t *ui)
{
    char text[96];
    if (ui->scan_failed)
        snprintf(text, sizeof text, "%s", tr(ui, "无法读取 /sd/ebook", "Cannot read /sd/ebook"));
    else if (!ui->browse_model.catalog.count)
        snprintf(text, sizeof text, "%s",
                 tr(ui, "把 EPUB / TXT 放入 /sd/ebook", "Put EPUB / TXT in /sd/ebook"));
    else
        snprintf(text, sizeof text, tr(ui, "共 %zu 本", "%zu books"),
                 ui->browse_model.catalog.count);
    lv_label_set_text(ui->home_status, text);
}

static void show_home(ebook_ui_t *ui)
{
    ui->view = VIEW_HOME;
    hide(ui->home, false);
    hide(ui->picker.root, true);
    hide(ui->reader_root, true);
    reset_input(ui);
    home_default_status(ui);
    focus_tile(ui);
}

/* ---------- picker/list views ---------- */

static size_t picker_count(const ebook_ui_t *ui)
{
    switch (ui->view) {
    case VIEW_LIBRARY: return ui->browse_model.files.count;
    case VIEW_RECENT: return ui->recent.count;
    case VIEW_SETTINGS: return SET_COUNT;
    case VIEW_TOC: return ui->engine ? ebook_engine_toc_count(ui->engine) : 0;
    case VIEW_BOOKMARKS: return (size_t)ui->progress.bookmark_count;
    default: return 0;
    }
}

static const char *picker_name(void *context, size_t index)
{
    ebook_ui_t *ui = context;
    switch (ui->view) {
    case VIEW_LIBRARY:
        return index < ui->browse_model.files.count ? ui->browse_model.files.names[index] : "";
    case VIEW_RECENT: {
        static char text[EBOOK_NAME_MAX];
        char base[EBOOK_NAME_MAX];
        if (index >= ui->recent.count)
            return "";
        epass_browse_display_name(ui->recent.items[index].name, base, sizeof base);
        display_name(base, text, sizeof text);
        return text;
    }
    case VIEW_SETTINGS:
        return setting_name(ui, (int)index);
    case VIEW_TOC:
        if (!ui->engine || ebook_engine_toc_get(ui->engine, index, ui->row_buf,
                                                sizeof ui->row_buf) != EBOOK_OK)
            return "…";
        return ui->row_buf;
    case VIEW_BOOKMARKS:
        return index < (size_t)ui->progress.bookmark_count
                   ? ui->progress.bookmarks[index].label : "";
    default:
        return "";
    }
}

static const char *picker_display_name(void *context, size_t index)
{
    ebook_ui_t *ui = context;
    static char text[EBOOK_NAME_MAX];
    epass_browse_display_name(index < ui->browse_model.files.count ? ui->browse_model.files.names[index] : "",
                              text, sizeof text);
    return text;
}

static epass_browse_tag_t picker_row_tag(void *context, size_t index)
{
    ebook_ui_t *ui = context;
    return ebook_row_is_dir(ui, index) ? EPASS_BROWSE_TAG_DIRECTORY : EPASS_BROWSE_TAG_NONE;
}

static const char *picker_heading(const ebook_ui_t *ui)
{
    switch (ui->view) {
    case VIEW_LIBRARY: return tr(ui, "书架", "Library");
    case VIEW_RECENT: return tr(ui, "最近阅读", "Recent");
    case VIEW_SETTINGS: return tr(ui, "阅读设置", "Reading settings");
    case VIEW_TOC: return tr(ui, "目录", "Contents");
    case VIEW_BOOKMARKS: return tr(ui, "书签", "Bookmarks");
    default: return "";
    }
}

static void picker_default_status(ebook_ui_t *ui)
{
    const char *text = "";
    switch (ui->view) {
    case VIEW_LIBRARY:
        if (ui->scan_failed)
            text = tr(ui, "无法读取 /sd/ebook", "Cannot read /sd/ebook");
        else if (!ui->browse_model.files.count)
            text = tr(ui, "暂无书籍，请放入 EPUB / TXT", "No books; put EPUB / TXT here");
        break;
    case VIEW_RECENT:
        if (!ui->recent.count)
            text = tr(ui, "暂无阅读记录", "No recent books");
        break;
    default:
        break;
    }
    lv_label_set_text(ui->picker.status, text);
}

static void refresh_picker(ebook_ui_t *ui)
{
    size_t count = picker_count(ui);
    if (!count)
        ui->selected = 0;
    else if (ui->selected >= count)
        ui->selected = count - 1;
    bool is_settings = ui->view == VIEW_SETTINGS;
    for (int i = 0; i < SET_COUNT; ++i)
        hide(ui->option_values[i], !is_settings);
    lv_label_set_text(ui->picker.heading, picker_heading(ui));
    if (ui->view == VIEW_LIBRARY)
        epass_browse_view_refresh(&ui->browse, count, ui->selected, picker_display_name,
                                  picker_row_tag, ui);
    else
        epass_picker_refresh(&ui->picker, count, ui->selected, picker_name, ui);
    char detail[EBOOK_NAME_MAX], subtitle[224], path[PATH_MAX], shown[EBOOK_NAME_MAX];
    detail[0] = subtitle[0] = 0;
    if (ui->view == VIEW_LIBRARY && count) {
        const char *name = ui->browse_model.files.names[ui->selected];
        if (ebook_row_is_dir(ui, ui->selected)) {
            epass_browse_display_name(name, detail, sizeof detail);
        } else {
            display_name(name, shown, sizeof shown);
            snprintf(detail, sizeof detail, "%s", shown);
            ebook_book_id_t id;
            ebook_progress_t progress;
            memset(&id, 0, sizeof id);
            ebook_progress_init(&progress);
            bool have_id = book_path_from_name(name, path, sizeof path) &&
                           ebook_book_id_from_path(path, &id);
            bool have_progress = have_id && ebook_progress_load(path, &progress) && progress.valid;
            if (have_progress)
                snprintf(subtitle, sizeof subtitle, tr(ui, "%s · %.1f MB · 已读 %u%%",
                                                        "%s · %.1f MB · read %u%%"),
                         format_from_name(name), (double)id.bytes / 1048576.0, progress.percent);
            else
                snprintf(subtitle, sizeof subtitle, tr(ui, "%s · %.1f MB · 未读 0%%",
                                                        "%s · %.1f MB · unread 0%%"),
                         format_from_name(name), (double)id.bytes / 1048576.0);
        }
    } else if (ui->view == VIEW_RECENT && count) {
        const ebook_recent_t *item = &ui->recent.items[ui->selected];
        char base[EBOOK_NAME_MAX];
        epass_browse_display_name(item->name, base, sizeof base);
        display_name(base, shown, sizeof shown);
        snprintf(detail, sizeof detail, "%s", shown);
        snprintf(subtitle, sizeof subtitle, tr(ui, "上次阅读 %u%%", "Last read %u%%"), item->percent);
    } else if (ui->view == VIEW_SETTINGS) {
        int option = (int)ui->selected;
        char value[48];
        snprintf(detail, sizeof detail, "%s", setting_name(ui, option));
        snprintf(subtitle, sizeof subtitle, "%s", setting_help(ui, option));
        for (int i = 0; i < SET_COUNT; ++i) {
            setting_value(ui, i, setting_current(ui, i), value, sizeof value);
            lv_label_set_text(ui->option_values[i], value);
        }
    } else if (ui->view == VIEW_TOC && count) {
        char label[256];
        if (ebook_engine_toc_get(ui->engine, ui->selected, label, sizeof label) != EBOOK_OK)
            snprintf(label, sizeof label, "%s", "…");
        snprintf(detail, sizeof detail, "%s", label);
    } else if (ui->view == VIEW_BOOKMARKS && count) {
        snprintf(detail, sizeof detail, "%s", ui->progress.bookmarks[ui->selected].label);
    }
    lv_label_set_text(ui->picker.detail, detail);
    lv_label_set_text(ui->picker.subtitle, subtitle);
    picker_default_status(ui);
}

static void enter_picker(ebook_ui_t *ui, ebook_view_t view)
{
    ui->view = view;
    hide(ui->home, true);
    hide(ui->reader_root, true);
    hide(ui->picker.root, false);
    reset_input(ui);
    refresh_picker(ui);
}

static void leave_picker(ebook_ui_t *ui)
{
    if (ui->view == VIEW_SETTINGS && ui->settings_return == VIEW_READER && ui->engine) {
        show_reader(ui);
        return;
    }
    if (ui->view == VIEW_TOC || ui->view == VIEW_BOOKMARKS) {
        if (ui->engine) {
            show_reader(ui);
            return;
        }
    }
    show_home(ui);
}

/* ---------- render worker ---------- */

static void render_progress_cb(void *user, unsigned percent)
{
    atomic_store_explicit((atomic_uint *)user, percent > 100u ? 100u : percent,
                          memory_order_relaxed);
}

static void *render_worker_main(void *arg)
{
    ebook_ui_t *ui = arg;
    (void)setpriority(PRIO_PROCESS, 0, 10);
    for (;;) {
        pthread_mutex_lock(&ui->render_mu);
        while (!ui->render_stop && !ui->render_has_job)
            pthread_cond_wait(&ui->render_cv, &ui->render_mu);
        if (ui->render_stop) {
            pthread_mutex_unlock(&ui->render_mu);
            break;
        }
        int kind = ui->render_job_kind;
        ebook_engine_t *engine = ui->render_engine;
        uint16_t *pixels = ui->render_pixels;
        size_t capacity = ui->render_capacity;
        uint32_t seq = ui->render_job_seq;
        char open_path[PATH_MAX] = "";
        ebook_style_t open_style = {0};
        ebook_progress_t open_progress;
        ebook_book_id_t open_id;
        bool open_resume = false, open_have = false;
        ebook_style_t style = {0}, rollback_style = {0};
        char style_location[EBOOK_LOCATION_MAX] = "";
        size_t style_old_page = 0;
        bool style_have_location = false;
        bool style_ok = false, style_rollback = false;
        size_t style_pages = 0, style_current = 0;
        ebook_progress_init(&open_progress);
        ebook_book_id_clear(&open_id);
        if (kind == 1) {
            snprintf(open_path, sizeof open_path, "%s", ui->open_path);
            open_style = ui->open_style;
            open_progress = ui->open_progress;
            open_id = ui->open_id;
            open_resume = ui->open_resume;
            open_have = ui->open_have_progress;
        } else if (kind == 2) {
            style = ui->render_style;
            rollback_style = ui->render_rollback_style;
            snprintf(style_location, sizeof style_location, "%s", ui->render_style_location);
            style_old_page = ui->render_style_old_page;
            style_have_location = ui->render_style_have_location;
        }
        pthread_mutex_unlock(&ui->render_mu);

        ebook_result_t result = EBOOK_OK;
        ebook_engine_t *opened = NULL;
        size_t opened_pages = 0, opened_current = 0;
        ebook_progress_t opened_progress;
        ebook_progress_init(&opened_progress);
        if (kind == 1) {
            opened = ebook_engine_open(open_path, &open_style, &result);
            if (opened) {
                opened_pages = ebook_engine_page_count(opened);
                if (!opened_pages) {
                    ebook_engine_close(opened);
                    opened = NULL;
                    result = EBOOK_ERR_INVALID_BOOK;
                } else {
                    opened_progress = open_progress;
                    opened_progress.bytes = open_id.bytes;
                    opened_progress.mtime = open_id.mtime;
                    size_t page = 0;
                    bool located = false;
                    if (open_resume && open_have && opened_progress.valid &&
                        opened_progress.location[0]) {
                        bool clamped = false;
                        located = ebook_engine_go_to_location(opened, opened_progress.location,
                                                               &clamped) == EBOOK_OK;
                    }
                    if (located) {
                        page = ebook_engine_current_page(opened);
                    } else {
                        size_t fallback =
                            open_resume && open_have && opened_progress.valid
                                ? opened_progress.page : 0;
                        if (fallback >= opened_pages)
                            fallback = opened_pages - 1;
                        if (ebook_engine_go_to_page(opened, fallback) != EBOOK_OK)
                            fallback = 0;
                        page = fallback;
                    }
                    if (page >= opened_pages) {
                        page = opened_pages - 1;
                        if (ebook_engine_go_to_page(opened, page) != EBOOK_OK)
                            page = 0;
                    }
                    opened_pages = ebook_engine_page_count(opened);
                    opened_current = page;
                    opened_progress.page = (unsigned)page;
                    opened_progress.pages = (unsigned)opened_pages;
                    opened_progress.percent =
                        opened_pages <= 1 ? 100u
                                          : (unsigned)(page * 100u / (opened_pages - 1));
                    opened_progress.valid = true;
                    result = EBOOK_OK;
                }
            }
        } else if (kind == 2) {
            result = engine ? ebook_engine_set_style(engine, &style) : EBOOK_ERR_STATE;
            if (result == EBOOK_OK) {
                size_t pages = ebook_engine_page_count(engine);
                if (!pages) {
                    result = EBOOK_ERR_RENDER;
                } else {
                    size_t target = style_old_page < pages ? style_old_page : pages - 1;
                    if (style_have_location &&
                        ebook_engine_go_to_location(engine, style_location, NULL) == EBOOK_OK) {
                        target = ebook_engine_current_page(engine);
                        if (target >= pages)
                            target = pages - 1;
                    } else if (ebook_engine_go_to_page(engine, target) != EBOOK_OK) {
                        target = 0;
                    }
                    style_pages = pages;
                    style_current = target;
                    style_ok = true;
                }
            }
            if (!style_ok && engine &&
                ebook_engine_set_style(engine, &rollback_style) == EBOOK_OK) {
                size_t pages = ebook_engine_page_count(engine);
                if (pages) {
                    size_t target = style_old_page < pages ? style_old_page : pages - 1;
                    if (style_have_location &&
                        ebook_engine_go_to_location(engine, style_location, NULL) == EBOOK_OK) {
                        target = ebook_engine_current_page(engine);
                        if (target >= pages)
                            target = pages - 1;
                    } else if (ebook_engine_go_to_page(engine, target) != EBOOK_OK) {
                        target = 0;
                    }
                    style_pages = pages;
                    style_current = target;
                    style_rollback = true;
                }
            }
        } else {
            atomic_store_explicit(&ui->render_progress, 0, memory_order_relaxed);
            result = engine ? ebook_engine_render_page(engine, pixels, capacity,
                                                       render_progress_cb,
                                                       &ui->render_progress)
                            : EBOOK_ERR_STATE;
        }
        pthread_mutex_lock(&ui->render_mu);
        if (kind == 1) {
            ui->open_done_engine = opened;
            ui->open_done_pages = opened_pages;
            ui->open_done_current = opened_current;
            ui->open_done_progress = opened_progress;
        } else if (kind == 2) {
            ui->style_done_ok = style_ok;
            ui->style_rollback_ok = style_rollback;
            ui->style_done_pages = style_pages;
            ui->style_done_current = style_current;
        }
        ui->render_done_result = result;
        ui->render_done_seq = seq;
        ui->render_done = true;
        ui->render_has_job = false;
        pthread_cond_broadcast(&ui->render_cv);
        pthread_mutex_unlock(&ui->render_mu);
    }
    return NULL;
}

static void render_worker_stop(ebook_ui_t *ui)
{
    if (!ui->render_worker_ready)
        return;
    pthread_mutex_lock(&ui->render_mu);
    ui->render_stop = true;
    pthread_cond_broadcast(&ui->render_cv);
    pthread_mutex_unlock(&ui->render_mu);
    pthread_join(ui->render_thread, NULL);
    ui->render_worker_ready = false;
    pthread_cond_destroy(&ui->render_cv);
    pthread_mutex_destroy(&ui->render_mu);
}

static void render_request(ebook_ui_t *ui, uint32_t seq)
{
    pthread_mutex_lock(&ui->render_mu);
    ui->render_job_kind = 0;
    ui->render_engine = ui->engine;
    ui->render_pixels = ui->pixels;
    ui->render_capacity = ui->pixel_count;
    ui->render_job_seq = seq;
    ui->render_done = false;
    ui->render_has_job = true;
    pthread_cond_signal(&ui->render_cv);
    pthread_mutex_unlock(&ui->render_mu);
}

static void open_request(ebook_ui_t *ui, uint32_t seq)
{
    pthread_mutex_lock(&ui->render_mu);
    ui->render_job_kind = 1;
    ui->render_job_seq = seq;
    ui->render_done = false;
    ui->render_has_job = true;
    pthread_cond_signal(&ui->render_cv);
    pthread_mutex_unlock(&ui->render_mu);
}

static void style_request(ebook_ui_t *ui, uint32_t seq)
{
    pthread_mutex_lock(&ui->render_mu);
    ui->render_job_kind = 2;
    ui->render_engine = ui->engine;
    ui->render_job_seq = seq;
    ui->render_done = false;
    ui->render_has_job = true;
    pthread_cond_signal(&ui->render_cv);
    pthread_mutex_unlock(&ui->render_mu);
}

/* Single background progress writer. Submitting again while a write is in
 * progress replaces the queued snapshot, so the newest page always wins and
 * the UI never waits for fsync during normal reading. */
static void *progress_writer_main(void *arg)
{
    ebook_ui_t *ui = arg;
    for (;;) {
        pthread_mutex_lock(&ui->save_mu);
        while (!ui->save_stop && !ui->save_has_job)
            pthread_cond_wait(&ui->save_cv, &ui->save_mu);
        if (ui->save_stop && !ui->save_has_job) {
            pthread_mutex_unlock(&ui->save_mu);
            break;
        }
        char path[PATH_MAX];
        snprintf(path, sizeof path, "%s", ui->save_path);
        ebook_progress_t progress = ui->save_progress;
        uint64_t seq = ui->save_pending_seq;
        ui->save_has_job = false;
        ui->save_busy = true;
        ui->save_running_seq = seq;
        pthread_mutex_unlock(&ui->save_mu);

        bool ok = ebook_progress_save(path, &progress);

        pthread_mutex_lock(&ui->save_mu);
        ui->save_last_ok = ok;
        ui->save_done_seq = seq;
        ui->save_busy = false;
        pthread_cond_broadcast(&ui->save_cv);
        pthread_mutex_unlock(&ui->save_mu);
    }
    return NULL;
}

static bool progress_writer_start(ebook_ui_t *ui)
{
    if (pthread_mutex_init(&ui->save_mu, NULL) != 0)
        return false;
    if (pthread_cond_init(&ui->save_cv, NULL) != 0) {
        pthread_mutex_destroy(&ui->save_mu);
        return false;
    }
    if (pthread_create(&ui->save_thread, NULL, progress_writer_main, ui) != 0) {
        pthread_cond_destroy(&ui->save_cv);
        pthread_mutex_destroy(&ui->save_mu);
        return false;
    }
    ui->save_worker_ready = true;
    return true;
}

static void progress_writer_stop(ebook_ui_t *ui)
{
    if (!ui->save_worker_ready)
        return;
    pthread_mutex_lock(&ui->save_mu);
    ui->save_stop = true;
    pthread_cond_broadcast(&ui->save_cv);
    pthread_mutex_unlock(&ui->save_mu);
    pthread_join(ui->save_thread, NULL);
    ui->save_worker_ready = false;
    pthread_cond_destroy(&ui->save_cv);
    pthread_mutex_destroy(&ui->save_mu);
}

static uint64_t progress_save_submit(ebook_ui_t *ui, const char *path,
                                     const ebook_progress_t *progress)
{
    if (!ui->save_worker_ready || !path || !progress)
        return 0;
    pthread_mutex_lock(&ui->save_mu);
    uint64_t seq = ui->save_pending_seq + 1;
    ui->save_pending_seq = seq;
    snprintf(ui->save_path, sizeof ui->save_path, "%s", path);
    ui->save_progress = *progress;
    ui->save_has_job = true;
    pthread_cond_signal(&ui->save_cv);
    pthread_mutex_unlock(&ui->save_mu);
    return seq;
}

static bool progress_save_wait(ebook_ui_t *ui, uint64_t seq)
{
    if (!seq || !ui->save_worker_ready)
        return false;
    pthread_mutex_lock(&ui->save_mu);
    while (ui->save_done_seq < seq)
        pthread_cond_wait(&ui->save_cv, &ui->save_mu);
    bool ok = ui->save_last_ok;
    pthread_mutex_unlock(&ui->save_mu);
    return ok;
}

/* ---------- reader page/status/chrome ---------- */

static unsigned reader_percent(size_t page, size_t pages)
{
    if (pages <= 1)
        return 100;
    return (unsigned)(page * 100u / (pages - 1));
}

static void update_reader_chrome(ebook_ui_t *ui)
{
    char fallback[EBOOK_NAME_MAX];
    const char *title = NULL;
    if (ui->engine) {
        const ebook_metadata_t *meta = ebook_engine_metadata(ui->engine);
        if (meta && meta->title[0])
            title = meta->title;
    }
    if (!title) {
        const char *base = strrchr(ui->reader_path, '/');
        display_name(base ? base + 1 : ui->reader_path, fallback, sizeof fallback);
        title = fallback;
    }
    lv_label_set_text(ui->reader_title, title);
    if (ui->engine) {
        lv_label_set_text_fmt(ui->reader_count, "%zu / %zu", ui->reader_current + 1,
                              ui->reader_pages);
        lv_bar_set_value(ui->reader_progress,
                         (int32_t)reader_percent(ui->reader_current, ui->reader_pages), LV_ANIM_OFF);
    } else {
        lv_label_set_text_static(ui->reader_count, "…");
        lv_bar_set_value(ui->reader_progress, 0, LV_ANIM_OFF);
    }
}

static void style_loading_placeholder(ebook_ui_t *ui)
{
    uint32_t bg, fg, muted, icon_bg, bar_bg;
    reader_palette((ebook_theme_t)ui->prefs.theme, &bg, &fg, &muted, &icon_bg, &bar_bg);
    (void)fg;
    lv_obj_set_style_bg_color(ui->placeholder, lv_color_hex(bg), 0);
    lv_obj_set_style_bg_color(ui->placeholder_icon, lv_color_hex(icon_bg), 0);
    lv_obj_set_style_text_color(ui->placeholder_icon, lv_color_hex(muted), 0);
    lv_obj_set_style_text_color(ui->placeholder_label, lv_color_hex(muted), 0);
    lv_obj_set_style_text_color(ui->placeholder_hint, lv_color_hex(muted), 0);
    lv_obj_set_style_bg_color(ui->placeholder_bar, lv_color_hex(bar_bg), LV_PART_MAIN);
    lv_obj_set_style_bg_color(ui->placeholder_bar, lv_color_hex(0x62a0ea), LV_PART_INDICATOR);
}

static void show_reader_error_placeholder(ebook_ui_t *ui)
{
    ui->page_pending = false;
    ui->page_failed = true;
    style_loading_placeholder(ui);
    lv_label_set_text(ui->placeholder_label, tr(ui, "无法显示此页", "Cannot show this page"));
    lv_label_set_text(ui->placeholder_hint, tr(ui, "请翻到其他页后重试", "Turn to another page to retry"));
    lv_bar_set_value(ui->placeholder_bar, 0, LV_ANIM_OFF);
    hide(ui->placeholder_bar, true);
    hide(ui->reader_image, true);
    hide(ui->placeholder, false);
    update_reader_chrome(ui);
}

static void reader_begin_loading(ebook_ui_t *ui)
{
    ui->render_request_seq++;
    if (!ui->render_request_seq)
        ui->render_request_seq = 1;
    ui->page_pending = true;
    ui->page_failed = false;
    ui->loading_dots = 0;
    ui->loading_dots_at = lv_tick_get();
    ui->shown_progress = UINT_MAX;
    atomic_store_explicit(&ui->render_progress, 0, memory_order_relaxed);
    style_loading_placeholder(ui);
    lv_label_set_text_fmt(ui->placeholder_hint, tr(ui, "第 %zu / %zu 页 · 请稍候",
                                                    "Page %zu / %zu · please wait"),
                          ui->reader_current + 1, ui->reader_pages);
    lv_bar_set_value(ui->placeholder_bar, 0, LV_ANIM_OFF);
    hide(ui->placeholder_bar, false);
    hide(ui->reader_image, true);
    hide(ui->placeholder, false);
    update_reader_chrome(ui);
    render_request(ui, ui->render_request_seq);
}

static void reader_begin_open_loading(ebook_ui_t *ui)
{
    ui->render_request_seq++;
    if (!ui->render_request_seq)
        ui->render_request_seq = 1;
    ui->page_pending = false;
    ui->page_failed = false;
    ui->leave_after_render = false;
    ui->loading_dots = 0;
    ui->loading_dots_at = lv_tick_get();
    ui->shown_progress = UINT_MAX;
    style_loading_placeholder(ui);
    lv_label_set_text(ui->placeholder_label, tr(ui, "正在打开", "Opening"));
    lv_label_set_text_static(ui->placeholder_hint, "");
    hide(ui->placeholder_bar, true);
    hide(ui->reader_image, true);
    hide(ui->placeholder, false);
    update_reader_chrome(ui);
    show_reader(ui);
    open_request(ui, ui->render_request_seq);
}

static void reader_request_page(ebook_ui_t *ui, size_t page)
{
    if (!ui->engine || ui->page_pending)
        return;
    size_t pages = ebook_engine_page_count(ui->engine);
    if (!pages || page >= pages || ebook_engine_go_to_page(ui->engine, page) != EBOOK_OK) {
        ui->reader_current = page < pages ? page : pages ? pages - 1 : 0;
        show_reader_error_placeholder(ui);
        return;
    }
    ui->reader_pages = pages;
    ui->reader_current = page;
    reader_begin_loading(ui);
}

static void reader_poll_ready(ebook_ui_t *ui)
{
    if (!ui->page_pending)
        return;
    unsigned progress = atomic_load_explicit(&ui->render_progress, memory_order_relaxed);
    uint32_t now = lv_tick_get();
    if (progress != ui->shown_progress) {
        ui->shown_progress = progress;
        if (progress > 0) {
            lv_label_set_text_fmt(ui->placeholder_label, tr(ui, "正在渲染页面 %u%%",
                                                             "Rendering page %u%%"), progress);
            lv_bar_set_value(ui->placeholder_bar, (int32_t)progress, LV_ANIM_OFF);
        }
    }
    if (progress == 0) {
        if ((int32_t)(now - ui->loading_dots_at) >= 0) {
            ui->loading_dots = (ui->loading_dots + 1u) % EBOOK_LOADING_DOTS;
            ui->loading_dots_at = now + EBOOK_LOADING_DOT_MS;
            static const char *const dots[] = {"", ".", "..", "..."};
            char label[96];
            snprintf(label, sizeof label, "%s%s", tr(ui, "正在排版", "Preparing page"),
                     dots[ui->loading_dots]);
            lv_label_set_text(ui->placeholder_label, label);
        }
        lv_bar_set_value(ui->placeholder_bar, 0, LV_ANIM_OFF);
    }

    bool ready = false;
    uint32_t seq = 0;
    ebook_result_t result = EBOOK_OK;
    pthread_mutex_lock(&ui->render_mu);
    if (ui->render_done && ui->render_job_kind == 0 &&
        ui->render_done_seq == ui->render_request_seq) {
        ready = true;
        seq = ui->render_done_seq;
        result = ui->render_done_result;
        ui->render_done = false;
    }
    pthread_mutex_unlock(&ui->render_mu);
    if (!ready || seq != ui->render_request_seq)
        return;
    if (result != EBOOK_OK) {
        show_reader_error_placeholder(ui);
        return;
    }
    int next = ui->dsc_next;
    ui->dsc_next ^= 1;
    if (ui->dsc_current >= 0)
        lv_image_cache_drop(&ui->page_dsc[ui->dsc_current]);
    lv_image_cache_drop(&ui->page_dsc[next]);
    memset(&ui->page_dsc[next], 0, sizeof ui->page_dsc[next]);
    ui->page_dsc[next].header.magic = LV_IMAGE_HEADER_MAGIC;
    ui->page_dsc[next].header.cf = LV_COLOR_FORMAT_RGB565;
    ui->page_dsc[next].header.w = (uint32_t)ui->reader_w;
    ui->page_dsc[next].header.h = (uint32_t)ui->reader_h;
    ui->page_dsc[next].header.stride = (uint32_t)ui->reader_w * 2u;
    ui->page_dsc[next].data_size = (uint32_t)ui->pixel_count * 2u;
    ui->page_dsc[next].data = (const uint8_t *)ui->pixels;
    lv_image_set_src(ui->reader_image, &ui->page_dsc[next]);
    lv_obj_invalidate(ui->reader_image);
    ui->dsc_current = next;
    ui->page_pending = false;
    ui->page_failed = false;
    hide(ui->placeholder, true);
    hide(ui->reader_image, false);
    update_reader_chrome(ui);
    if (ui->nav_mode != NAV_HIDDEN)
        nav_refresh_actual(ui);
    ui->progress_dirty = true;
    ui->progress_dirty_at = lv_tick_get();
}

static void poll_style_loading(ebook_ui_t *ui)
{
    if (!ui->page_pending)
        return;
    uint32_t now = lv_tick_get();
    if ((int32_t)(now - ui->loading_dots_at) >= 0) {
        ui->loading_dots = (ui->loading_dots + 1u) % EBOOK_LOADING_DOTS;
        ui->loading_dots_at = now + EBOOK_LOADING_DOT_MS;
        static const char *const dots[] = {"", ".", "..", "..."};
        char label[96];
        snprintf(label, sizeof label, "%s%s", tr(ui, "正在应用版式", "Applying layout"),
                 dots[ui->loading_dots]);
        lv_label_set_text(ui->placeholder_label, label);
    }
    bool ready = false, ok = false, rolled = false;
    size_t pages = 0, current = 0;
    pthread_mutex_lock(&ui->render_mu);
    if (ui->render_done && ui->render_job_kind == 2 &&
        ui->render_done_seq == ui->render_request_seq) {
        ready = true;
        ok = ui->style_done_ok;
        rolled = ui->style_rollback_ok;
        pages = ui->style_done_pages;
        current = ui->style_done_current;
        ui->render_done = false;
    }
    pthread_mutex_unlock(&ui->render_mu);
    if (!ready)
        return;
    ui->page_pending = false;
    if (ok && pages) {
        ui->reader_pages = pages;
        ui->reader_current = current;
        ui->page_failed = false;
        reader_request_page(ui, current);
        return;
    }
    if (rolled && pages) {
        ui->reader_pages = pages;
        ui->reader_current = current;
        ui->page_failed = false;
        reader_request_page(ui, current);
        const char *message = tr(ui, "设置已保存，但版式应用失败，已恢复原样式",
                                 "Settings saved, but layout failed; old style restored");
        if (ui->view == VIEW_SETTINGS)
            lv_label_set_text(ui->picker.status, message);
        else
            toast_show(ui, message);
        return;
    }
    show_reader_error_placeholder(ui);
    const char *message = tr(ui, "版式应用失败，已保留原阅读页",
                             "Layout failed; kept the previous page");
    if (ui->view == VIEW_SETTINGS)
        lv_label_set_text(ui->picker.status, message);
    else
        toast_show(ui, message);
}

static void poll_loading(ebook_ui_t *ui, uint32_t now)
{
    (void)now;
    reader_poll_ready(ui);
}

static void show_reader(ebook_ui_t *ui)
{
    if (!ui->engine && !ui->open_pending)
        return;
    ui->view = VIEW_READER;
    ui->nav_mode = NAV_HIDDEN;
    ui->nav_focus = NAV_BTN_PROGRESS;
    ui->nav_preview_page = ui->reader_current;
    ui->reader_enter_down = false;
    ui->reader_enter_long_fired = false;
    ui->reader_quick_swallow_release = false;
    epass_adjust_cancel(&ui->nav_adjust);
    hide(ui->nav_root, true);
    hide(ui->nav_cursor_page, true);
    ui->image_view_open = false;
    hide(ui->image_view_root, true);
    hide(ui->home, true);
    hide(ui->picker.root, true);
    hide(ui->reader_root, false);
    reset_input(ui);
}

static void toast_show(ebook_ui_t *ui, const char *text)
{
    if (!ui->reader_toast || !text)
        return;
    lv_label_set_text(ui->reader_toast_label, text);
    hide(ui->reader_toast, false);
    ui->toast_until = lv_tick_get() + EBOOK_TOAST_MS;
}

/* ---------- reader book lifecycle ---------- */

static bool reader_progress_snapshot(ebook_ui_t *ui)
{
    if (!ui->engine)
        return false;
    size_t pages = ebook_engine_page_count(ui->engine);
    size_t page = ebook_engine_current_page(ui->engine);
    if (!pages)
        return false;
    if (page >= pages)
        page = pages - 1;
    ui->progress.bytes = ui->book_id.bytes;
    ui->progress.mtime = ui->book_id.mtime;
    ui->progress.page = (unsigned)page;
    ui->progress.pages = (unsigned)pages;
    ui->progress.percent = reader_percent(page, pages);
    ui->progress.valid = true;
    char location[EBOOK_LOCATION_MAX] = "";
    if (ebook_engine_get_location(ui->engine, location, sizeof location) == EBOOK_OK)
        memcpy(ui->progress.location, location, strlen(location) + 1);
    else
        ui->progress.location[0] = 0;
    return true;
}

static bool save_reader_progress(ebook_ui_t *ui)
{
    if (!reader_progress_snapshot(ui))
        return false;
    bool ok;
    if (ui->save_worker_ready) {
        uint64_t seq = progress_save_submit(ui, ui->reader_path, &ui->progress);
        ok = progress_save_wait(ui, seq);
        ui->progress_dirty = false;
    } else {
        ok = ebook_progress_save(ui->reader_path, &ui->progress);
        ui->progress_dirty = false;
    }
    if (ok && !ui->reader_external) {
        ebook_recent_touch(&ui->recent, &ui->book_id, ui->progress.percent);
        (void)ebook_recent_save(&ui->recent);
    }
    return ok;
}

static void progress_autosave_tick(ebook_ui_t *ui, uint32_t now)
{
    if (!ui->engine || ui->page_pending || !ui->progress_dirty)
        return;
    if ((int32_t)(now - ui->progress_dirty_at) < (int32_t)EBOOK_AUTOSAVE_DEBOUNCE_MS)
        return;
    ui->progress_dirty = false;
    if (!reader_progress_snapshot(ui))
        return;
    if (ui->save_worker_ready) {
        (void)progress_save_submit(ui, ui->reader_path, &ui->progress);
    } else {
        (void)ebook_progress_save(ui->reader_path, &ui->progress);
    }
}

static void reader_return_to_view(ebook_ui_t *ui, ebook_view_t return_view, size_t return_row,
                                  bool external, bool saved)
{
    if (external) {
        ui->should_exit = true;
        return;
    }
    const char *failed = tr(ui, "进度保存失败，请检查存储卡", "Cannot save progress; check the card");
    if (return_view == VIEW_LIBRARY || return_view == VIEW_RECENT) {
        ui->selected = return_row;
        enter_picker(ui, return_view);
        if (!saved)
            lv_label_set_text(ui->picker.status, failed);
    } else {
        show_home(ui);
        if (!saved)
            lv_label_set_text(ui->home_status, failed);
    }
}

static void leave_reader(ebook_ui_t *ui)
{
    if (!ui->engine || ui->page_pending)
        return;
    ui->leave_after_render = false;
    bool saved = save_reader_progress(ui);
    ebook_view_t return_view = ui->reader_return;
    size_t return_row = ui->reader_return_row;
    bool external = ui->reader_external;
    if (ui->dsc_current >= 0)
        lv_image_cache_drop(&ui->page_dsc[ui->dsc_current]);
    lv_image_set_src(ui->reader_image, NULL);
    ui->dsc_current = -1;
    ui->dsc_next = 0;
    memset(ui->page_dsc, 0, sizeof ui->page_dsc);
    ebook_engine_close(ui->engine);
    ui->engine = NULL;
    free(ui->pixels);
    ui->pixels = NULL;
    ui->pixel_count = 0;
    ui->page_pending = false;
    ui->page_failed = false;
    ui->toast_until = 0;
    hide(ui->reader_toast, true);
    hide(ui->reader_root, true);
    ui->reader_external = false;
    ebook_progress_init(&ui->progress);
    ebook_book_id_clear(&ui->book_id);
    reset_input(ui);
    reader_return_to_view(ui, return_view, return_row, external, saved);
}

static void report_open_error(ebook_ui_t *ui, ebook_result_t error)
{
    const char *message;
    if (error == EBOOK_ERR_UNSUPPORTED)
        message = tr(ui, "暂不支持此 EPUB 结构", "This EPUB layout is not supported");
    else if (error == EBOOK_ERR_IO)
        message = tr(ui, "文件不存在或无法读取", "File is missing or unreadable");
    else if (error == EBOOK_ERR_MEMORY)
        message = tr(ui, "内存不足，无法打开此书", "Not enough memory to open this book");
    else
        message = tr(ui, "无法打开这本书", "Cannot open this book");
    if (ui->view == VIEW_HOME)
        lv_label_set_text(ui->home_status, message);
    else
        lv_label_set_text(ui->picker.status, message);
}

static void poll_open(ebook_ui_t *ui)
{
    bool ready = false;
    ebook_result_t result = EBOOK_OK;
    ebook_engine_t *engine = NULL;
    size_t pages = 0, current = 0;
    ebook_progress_t progress;
    ebook_progress_init(&progress);
    pthread_mutex_lock(&ui->render_mu);
    if (ui->render_done && ui->render_job_kind == 1 &&
        ui->render_done_seq == ui->render_request_seq) {
        ready = true;
        result = ui->render_done_result;
        engine = ui->open_done_engine;
        ui->open_done_engine = NULL;
        pages = ui->open_done_pages;
        current = ui->open_done_current;
        progress = ui->open_done_progress;
        ui->render_done = false;
    }
    pthread_mutex_unlock(&ui->render_mu);
    if (!ready)
        return;
    ui->open_pending = false;
    uint16_t *pixels = ui->open_pixels;
    ui->open_pixels = NULL;
    if (!engine || result != EBOOK_OK) {
        if (engine)
            ebook_engine_close(engine);
        free(pixels);
        ui->open_pixel_count = 0;
        bool cancelled = ui->leave_after_render;
        ebook_view_t return_view = ui->open_return;
        size_t return_row = ui->open_return_row;
        bool external = ui->open_external;
        ui->leave_after_render = false;
        ui->page_pending = false;
        ui->page_failed = false;
        ui->toast_until = 0;
        hide(ui->reader_toast, true);
        hide(ui->reader_root, true);
        ui->reader_external = false;
        ebook_progress_init(&ui->progress);
        ebook_book_id_clear(&ui->book_id);
        reset_input(ui);
        reader_return_to_view(ui, return_view, return_row, external && cancelled, true);
        if (!cancelled)
            report_open_error(ui, result != EBOOK_OK ? result : EBOOK_ERR_INTERNAL);
        return;
    }
    ui->engine = engine;
    ui->pixels = pixels;
    ui->pixel_count = ui->open_pixel_count;
    ui->open_pixel_count = 0;
    ui->reader_pages = pages;
    ui->reader_current = current;
    ui->progress = progress;
    bool recent_ok = true;
    if (!ui->reader_external) {
        ebook_recent_touch(&ui->recent, &ui->book_id, ui->progress.percent);
        recent_ok = ebook_recent_save(&ui->recent);
        if (ui->reader_return == VIEW_RECENT)
            ui->reader_return_row = 0;
    }
    if (ui->leave_after_render) {
        ui->leave_after_render = false;
        leave_reader(ui);
        return;
    }
    reader_begin_loading(ui);
    if (!recent_ok)
        toast_show(ui, tr(ui, "无法保存最近阅读", "Cannot save recent books"));
}

static void open_book_now(ebook_ui_t *ui, const char *path, ebook_view_t return_view,
                          size_t return_row, bool external, bool resume)
{
    if (ui->open_pending || ui->engine)
        return;
    ebook_book_id_t id;
    if (!path || !*path || strlen(path) >= PATH_MAX ||
        !ebook_book_id_from_path(path, &id)) {
        report_open_error(ui, EBOOK_ERR_IO);
        return;
    }
    int width = ui->reader_w, height = ui->reader_h;
    size_t pixel_count = (size_t)width * (size_t)height;
    uint16_t *pixels = malloc(pixel_count * sizeof(*pixels));
    if (!pixels) {
        report_open_error(ui, EBOOK_ERR_MEMORY);
        return;
    }
    ebook_progress_t progress;
    bool have_progress = ebook_progress_load(path, &progress);
    if (!have_progress)
        ebook_progress_init(&progress);
    progress.bytes = id.bytes;
    progress.mtime = id.mtime;

    ui->open_pending = true;
    snprintf(ui->open_path, sizeof ui->open_path, "%s", path);
    ui->open_style = make_style(ui);
    ui->open_return = return_view;
    ui->open_return_row = return_row;
    ui->open_external = external;
    ui->open_resume = resume;
    ui->open_have_progress = have_progress;
    ui->open_id = id;
    ui->open_progress = progress;
    ui->open_pixels = pixels;
    ui->open_pixel_count = pixel_count;
    ui->open_done_engine = NULL;
    ui->open_done_pages = ui->open_done_current = 0;

    ui->reader_pages = 0;
    ui->reader_current = 0;
    ui->reader_return = return_view;
    ui->reader_return_row = return_row;
    ui->reader_external = external;
    ui->book_id = id;
    ui->progress = progress;
    snprintf(ui->reader_path, sizeof ui->reader_path, "%s", path);
    ui->page_pending = false;
    ui->page_failed = false;
    ui->progress_dirty = false;
    ui->leave_after_render = false;
    reader_begin_open_loading(ui);
}

static void open_resume_prompt(ebook_ui_t *ui, const char *path, ebook_view_t return_view,
                               size_t return_row, bool external, const ebook_progress_t *progress)
{
    if (strlen(path) >= sizeof ui->pending_path)
        return;
    snprintf(ui->pending_path, sizeof ui->pending_path, "%s", path);
    ui->pending_return = return_view;
    ui->pending_row = return_row;
    ui->pending_external = external;
    ui->pending_page = progress->page;
    ui->pending_pages = progress->pages;
    ui->pending_percent = progress->percent;
    epass_editor_begin(&ui->editor, 0, 1, 1, EPASS_EDIT_CHOICE);
    ui->prompt_kind = PROMPT_RESUME;
    lv_label_set_text(ui->prompt_title, tr(ui, "继续上次阅读？", "Resume last reading?"));
    lv_label_set_text(ui->prompt_value, tr(ui, "<  继续阅读  >", "<  Resume  >"));
    lv_label_set_text_fmt(ui->prompt_desc, tr(ui, "上次读到 %u%% · 第 %u / %u 页",
                                              "Last at %u%% · page %u / %u"),
                          progress->percent, progress->page + 1, progress->pages);
    lv_obj_remove_flag(ui->prompt, LV_OBJ_FLAG_HIDDEN);
    lv_obj_update_layout(ui->prompt);
    lv_obj_center(ui->prompt);
    lv_obj_move_foreground(ui->prompt);
    epass_key_indicator_clear(&ui->indicator);
}

static void request_open(ebook_ui_t *ui, const char *path, ebook_view_t return_view,
                         size_t return_row, bool external, bool restart)
{
    if (!path || strlen(path) >= PATH_MAX) {
        report_open_error(ui, EBOOK_ERR_ARGUMENT);
        return;
    }
    if (restart || ui->prefs.resume == EBOOK_RESUME_NEVER) {
        open_book_now(ui, path, return_view, return_row, external, false);
        return;
    }
    if (ui->prefs.resume == EBOOK_RESUME_ASK) {
        ebook_progress_t progress;
        if (ebook_progress_load(path, &progress) && progress.valid) {
            open_resume_prompt(ui, path, return_view, return_row, external, &progress);
            return;
        }
        open_book_now(ui, path, return_view, return_row, external, false);
        return;
    }
    open_book_now(ui, path, return_view, return_row, external, true);
}

/* ---------- bookmarks / TOC / details / progress ---------- */

static void show_bookmark_added_feedback(ebook_ui_t *ui, ebook_bookmark_add_result_t result)
{
    if (result == EBOOK_BOOKMARK_ADDED)
        toast_show(ui, tr(ui, "已添加书签", "Bookmark added"));
    else if (result == EBOOK_BOOKMARK_DUPLICATE)
        toast_show(ui, tr(ui, "本页已有书签", "This page already has a bookmark"));
    else if (result == EBOOK_BOOKMARK_FULL)
        toast_show(ui, tr(ui, "书签已满，请先删除", "Bookmark list is full"));
    else
        toast_show(ui, tr(ui, "无法添加书签", "Cannot add bookmark"));
}

static void add_bookmark(ebook_ui_t *ui)
{
    if (!ui->engine || ui->page_pending)
        return;
    char location[EBOOK_LOCATION_MAX], label[EBOOK_BOOKMARK_LABEL_MAX];
    if (ebook_engine_get_location(ui->engine, location, sizeof location) != EBOOK_OK ||
        !location[0]) {
        toast_show(ui, tr(ui, "无法获取阅读位置", "Cannot get reading position"));
        return;
    }
    if (ebook_engine_describe_current(ui->engine, label, sizeof label) != EBOOK_OK ||
        !label[0])
        snprintf(label, sizeof label, "%s", tr(ui, "当前页", "Current page"));
    ebook_bookmark_add_result_t result = ebook_bookmark_add(&ui->progress, location, label);
    show_bookmark_added_feedback(ui, result);
    if (result == EBOOK_BOOKMARK_ADDED && !save_reader_progress(ui))
        toast_show(ui, tr(ui, "书签已添加，但保存失败", "Bookmark added, but saving failed"));
}

static void open_toc(ebook_ui_t *ui)
{
    if (!ui->engine)
        return;
    if (!ebook_engine_toc_count(ui->engine)) {
        toast_show(ui, tr(ui, "本书暂无目录", "This book has no contents"));
        return;
    }
    ui->selected = 0;
    (void)save_reader_progress(ui);
    enter_picker(ui, VIEW_TOC);
}

static void open_bookmarks(ebook_ui_t *ui)
{
    if (ui->progress.bookmark_count <= 0) {
        toast_show(ui, tr(ui, "暂无书签", "No bookmarks"));
        return;
    }
    ui->selected = 0;
    (void)save_reader_progress(ui);
    enter_picker(ui, VIEW_BOOKMARKS);
}

static void copy_details_text(ebook_ui_t *ui, char *out, size_t capacity)
{
    const ebook_metadata_t *meta = ebook_engine_metadata(ui->engine);
    char title[EBOOK_ENGINE_TITLE_MAX] = "", author[EBOOK_ENGINE_AUTHOR_MAX] = "";
    if (meta) {
        snprintf(title, sizeof title, "%s", meta->title);
        snprintf(author, sizeof author, "%s", meta->author);
    }
    if (!title[0]) {
        display_name(strrchr(ui->reader_path, '/') ? strrchr(ui->reader_path, '/') + 1
                                                   : ui->reader_path,
                     title, sizeof title);
    }
    if (!author[0])
        snprintf(author, sizeof author, "%s", tr(ui, "未知作者", "Unknown author"));
    const char *format = meta && meta->format[0] ? meta->format
                                                  : format_from_name(ui->reader_path);
    const char *language = meta && meta->language[0] ? meta->language : "—";
    size_t pages = ebook_engine_page_count(ui->engine);
    size_t page = ebook_engine_current_page(ui->engine);
    unsigned percent = reader_percent(page, pages);
    double megabytes = (double)(meta ? meta->file_size : (uint64_t)ui->book_id.bytes) / 1048576.0;
    snprintf(out, capacity,
             tr(ui,
                "书名：%s\n作者：%s\n格式：%s\n语言：%s\n文件大小：%.1f MB\n页数：%zu 页（当前排版）\n阅读进度：%u%% · 第 %zu / %zu 页\n目录：%zu 项\n书签：%d 条\n位置：%s",
                "Title: %s\nAuthor: %s\nFormat: %s\nLanguage: %s\nSize: %.1f MB\nPages: %zu (current layout)\nProgress: %u%% · page %zu / %zu\nContents: %zu items\nBookmarks: %d\nPath: %s"),
             title, author, format, language, megabytes, pages,
             percent, page + 1, pages, ebook_engine_toc_count(ui->engine),
             ui->progress.bookmark_count, ui->reader_path);
}

static void open_details(ebook_ui_t *ui)
{
    if (!ui->engine)
        return;
    char text[1536];
    copy_details_text(ui, text, sizeof text);
    epass_details_open(&ui->details, tr(ui, "书籍详情", "Book details"), text);
}

static void open_jump_prompt(ebook_ui_t *ui)
{
    if (!ui->engine || ui->page_pending || !ui->reader_pages || ui->reader_pages > INT_MAX)
        return;
    epass_editor_begin(&ui->editor, 0, (int)ui->reader_pages - 1, (int)ui->reader_current,
                       EPASS_EDIT_ACCELERATE);
    ui->prompt_kind = PROMPT_JUMP;
    lv_label_set_text(ui->prompt_title, tr(ui, "跳转进度", "Go to page"));
    char value[80];
    snprintf(value, sizeof value, tr(ui, "<  第 %d / %zu 页 · %u%%  >",
                                    "<  Page %d / %zu · %u%%  >"),
             ui->editor.value + 1, ui->reader_pages,
             reader_percent((size_t)ui->editor.value, ui->reader_pages));
    lv_label_set_text(ui->prompt_value, value);
    lv_label_set_text(ui->prompt_desc, tr(ui, "按住 1 / 2 快进或快退；点按逐页", "Hold 1 / 2 to move faster; tap for one page"));
    lv_obj_remove_flag(ui->prompt, LV_OBJ_FLAG_HIDDEN);
    lv_obj_update_layout(ui->prompt);
    lv_obj_center(ui->prompt);
    lv_obj_move_foreground(ui->prompt);
}

static void refresh_prompt(ebook_ui_t *ui)
{
    if (ui->prompt_kind == PROMPT_NONE)
        return;
    char value[80], desc[160];
    if (ui->prompt_kind == PROMPT_SETTING) {
        setting_value(ui, ui->editing_option, ui->editor.value, value, sizeof value);
        char shown[96];
        snprintf(shown, sizeof shown, "<  %s  >", value);
        lv_label_set_text(ui->prompt_value, shown);
        lv_label_set_text(ui->prompt_desc, setting_help(ui, ui->editing_option));
    } else if (ui->prompt_kind == PROMPT_RESUME) {
        lv_label_set_text(ui->prompt_value, ui->editor.value
                                               ? tr(ui, "<  继续阅读  >", "<  Resume  >")
                                               : tr(ui, "<  从头开始  >", "<  Start over  >"));
        snprintf(desc, sizeof desc, tr(ui, "上次读到 %u%% · 第 %u / %u 页",
                                       "Last at %u%% · page %u / %u"),
                 ui->pending_percent, ui->pending_page + 1, ui->pending_pages);
        lv_label_set_text(ui->prompt_desc, desc);
    } else if (ui->prompt_kind == PROMPT_JUMP) {
        snprintf(value, sizeof value, tr(ui, "<  第 %d / %zu 页 · %u%%  >",
                                        "<  Page %d / %zu · %u%%  >"),
                 ui->editor.value + 1, ui->reader_pages,
                 reader_percent((size_t)ui->editor.value, ui->reader_pages));
        lv_label_set_text(ui->prompt_value, value);
        lv_label_set_text(ui->prompt_desc,
                          tr(ui, "按住 1 / 2 快进或快退；点按逐页",
                             "Hold 1 / 2 to move faster; tap for one page"));
    }
    lv_obj_update_layout(ui->prompt);
    lv_obj_center(ui->prompt);
}

static void hide_prompt(ebook_ui_t *ui)
{
    if (ui->prompt)
        lv_obj_add_flag(ui->prompt, LV_OBJ_FLAG_HIDDEN);
    ui->prompt_kind = PROMPT_NONE;
    ui->editing_option = -1;
}

static void open_setting_editor(ebook_ui_t *ui)
{
    int option = (int)ui->selected, min = 0, max = 0;
    if (option < 0 || option >= SET_COUNT)
        return;
    switch (option) {
    case SET_FONT: max = EBOOK_FONT_CHOICE_COUNT - 1; break;
    case SET_THEME: max = EBOOK_THEME_EYE; break;
    case SET_BRIGHTNESS: min = 1; max = 9; break;
    case SET_RESUME: max = EBOOK_RESUME_NEVER; break;
    default: return;
    }
    epass_editor_begin(&ui->editor, min, max, setting_current(ui, option), EPASS_EDIT_CHOICE);
    ui->prompt_kind = PROMPT_SETTING;
    ui->editing_option = option;
    lv_label_set_text(ui->prompt_title, setting_name(ui, option));
    refresh_prompt(ui);
    lv_obj_remove_flag(ui->prompt, LV_OBJ_FLAG_HIDDEN);
    lv_obj_update_layout(ui->prompt);
    lv_obj_center(ui->prompt);
    lv_obj_move_foreground(ui->prompt);
}

static bool request_reader_style(ebook_ui_t *ui, const ebook_style_t *old_style)
{
    if (!ui->engine || ui->page_pending || !old_style)
        return false;
    char location[EBOOK_LOCATION_MAX] = "";
    bool have_location = ebook_engine_get_location(ui->engine, location, sizeof location) == EBOOK_OK &&
                         location[0];
    size_t old_page = ebook_engine_current_page(ui->engine);
    ebook_style_t style = make_style(ui);
    ui->render_request_seq++;
    if (!ui->render_request_seq)
        ui->render_request_seq = 1;
    ui->page_pending = true;
    ui->page_failed = false;
    ui->loading_dots = 0;
    ui->loading_dots_at = lv_tick_get();
    ui->shown_progress = UINT_MAX;
    atomic_store_explicit(&ui->render_progress, 0, memory_order_relaxed);
    style_loading_placeholder(ui);
    lv_label_set_text(ui->placeholder_label, tr(ui, "正在应用版式", "Applying layout"));
    lv_label_set_text_fmt(ui->placeholder_hint,
                          tr(ui, "第 %zu / %zu 页 · 请稍候", "Page %zu / %zu · please wait"),
                          ui->reader_current + 1, ui->reader_pages);
    hide(ui->placeholder_bar, true);
    hide(ui->reader_image, true);
    hide(ui->placeholder, false);
    update_reader_chrome(ui);
    ui->render_style = style;
    ui->render_rollback_style = *old_style;
    snprintf(ui->render_style_location, sizeof ui->render_style_location, "%s", location);
    ui->render_style_old_page = old_page;
    ui->render_style_have_location = have_location;
    ui->style_done_ok = false;
    ui->style_rollback_ok = false;
    style_request(ui, ui->render_request_seq);
    return true;
}

static void commit_setting(ebook_ui_t *ui, int option, int value)
{
    ebook_prefs_t draft = ui->prefs;
    switch (option) {
    case SET_FONT: draft.font_index = (uint8_t)value; break;
    case SET_THEME: draft.theme = (uint8_t)value; break;
    case SET_BRIGHTNESS: draft.brightness = (uint8_t)value; break;
    case SET_RESUME: draft.resume = (uint8_t)value; break;
    default: return;
    }
    bool style_changed = draft.font_index != ui->prefs.font_index ||
                         draft.theme != ui->prefs.theme;
    if (style_changed && ui->engine && ui->page_pending) {
        lv_label_set_text(ui->picker.status,
                          tr(ui, "正在应用版式，请稍候", "Applying layout, please wait"));
        return;
    }
    ebook_style_t old_style = {0};
    if (style_changed && ui->engine)
        old_style = make_style(ui);
    if (!ebook_prefs_save(&draft)) {
        lv_label_set_text(ui->picker.status, tr(ui, "无法保存设置", "Cannot save settings"));
        return;
    }
    ui->prefs = draft;
    ebook_platform_set_brightness(ui->prefs.brightness);
    bool style_ok = true;
    if (ui->engine && style_changed)
        style_ok = request_reader_style(ui, &old_style);
    refresh_picker(ui);
    if (!style_ok)
        lv_label_set_text(ui->picker.status,
                          tr(ui, "设置已保存，但版式应用失败", "Settings saved, but layout failed"));
}

static void bookmark_jump(ebook_ui_t *ui, size_t index)
{
    if (!ui->engine || index >= (size_t)ui->progress.bookmark_count) {
        lv_label_set_text(ui->picker.status, tr(ui, "书签位置已失效", "Bookmark is no longer valid"));
        return;
    }
    const char *location = ui->progress.bookmarks[index].location;
    if (ebook_engine_go_to_location(ui->engine, location, NULL) != EBOOK_OK) {
        lv_label_set_text(ui->picker.status, tr(ui, "书签位置已失效", "Bookmark is no longer valid"));
        return;
    }
    size_t page = ebook_engine_current_page(ui->engine);
    reader_request_page(ui, page);
    show_reader(ui);
}

static void confirm_delete_bookmark(ebook_ui_t *ui)
{
    if (ui->selected >= (size_t)ui->progress.bookmark_count)
        return;
    epass_confirm_open(&ui->confirm, tr(ui, "删除这条书签？", "Delete this bookmark?"),
                       ui->progress.bookmarks[ui->selected].label,
                       tr(ui, "取消", "Cancel"), tr(ui, "删除", "Delete"), true, 0,
                       CONFIRM_DELETE_BOOKMARK);
}

static void open_book_list_popup(ebook_ui_t *ui)
{
    size_t count = picker_count(ui);
    if (!count || ui->selected >= count)
        return;
    const char *items[] = {tr(ui, "阅读", "Read"), tr(ui, "从头阅读", "Start over"),
                           tr(ui, "返回", "Back")};
    char title[EBOOK_NAME_MAX], shown[EBOOK_NAME_MAX];
    const char *name = ui->view == VIEW_RECENT ? ui->recent.items[ui->selected].name
                                               : ui->browse_model.files.names[ui->selected];
    display_name(name, shown, sizeof shown);
    snprintf(title, sizeof title, "%s", shown);
    epass_popup_menu_open(&ui->popup, title, tr(ui, "选择操作", "Choose an action"),
                          items, 3, 0, 0, POPUP_BOOK_LIST);
}

static void open_directory_details(ebook_ui_t *ui)
{
    if (ui->selected >= ui->browse_model.files.count || !ebook_row_is_dir(ui, ui->selected))
        return;
    char rel[PATH_MAX], shown[EBOOK_NAME_MAX];
    snprintf(rel, sizeof rel, "%s", ui->browse_model.files.names[ui->selected]);
    size_t len = strlen(rel);
    if (len && rel[len - 1] == '/')
        rel[len - 1] = 0;
    epass_browse_display_name(rel, shown, sizeof shown);
    size_t children = epass_browse_model_child_count(&ui->browse_model, ui->selected);
    char text[1024];
    snprintf(text, sizeof text,
             tr(ui, "名称：%s\n位置：%s/%s\n项目：%zu 项",
                "Name: %s\nLocation: %s/%s\nItems: %zu"),
             shown, EBOOK_DIR, rel, children);
    epass_details_open(&ui->details, tr(ui, "目录详情", "Folder details"), text);
}

static void open_bookmark_popup(ebook_ui_t *ui)
{
    if (ui->selected >= (size_t)ui->progress.bookmark_count)
        return;
    const char *items[] = {tr(ui, "跳转", "Go to"), tr(ui, "删除书签", "Delete bookmark"),
                           tr(ui, "返回", "Back")};
    epass_popup_menu_open(&ui->popup, ui->progress.bookmarks[ui->selected].label, NULL,
                          items, 3, 0, 1 << 1, POPUP_BOOKMARKS);
}

static void nav_set_focus(ebook_ui_t *ui)
{
    for (int i = 0; i < NAV_BTN_COUNT; ++i)
        lv_obj_set_style_bg_color(ui->nav_buttons[i],
                                  lv_color_hex(i == (int)ui->nav_focus ? EPASS_COL_BTN_FOCUS
                                                                      : EPASS_COL_BTN),
                                  0);
}

static void nav_refresh_actual(ebook_ui_t *ui)
{
    if (!ui->nav_root)
        return;
    char page_text[64], pct_text[24];
    snprintf(page_text, sizeof page_text, tr(ui, "第 %zu / %zu 页", "Page %zu / %zu"),
             ui->reader_current + 1, ui->reader_pages);
    lv_label_set_text(ui->nav_current_page, page_text);
    unsigned percent = reader_percent(ui->reader_current, ui->reader_pages);
    snprintf(pct_text, sizeof pct_text, "%u%%", percent);
    lv_label_set_text(ui->nav_current_pct, pct_text);
    lv_bar_set_value(ui->nav_bar, (int32_t)percent, LV_ANIM_OFF);
}

static void nav_hide_cursor(ebook_ui_t *ui)
{
    hide(ui->nav_cursor_page, true);
    uint32_t duration = ui->reader_pages > 1 ? (uint32_t)(ui->reader_pages - 1) : 0;
    epass_timeline_update(&ui->nav_timeline, duration, 0, false, false, false, 0, 0);
}

static void nav_update_cursor(ebook_ui_t *ui, uint32_t now)
{
    if (ui->nav_mode != NAV_PROGRESS_EDIT)
        return;
    uint32_t duration = ui->reader_pages > 1 ? (uint32_t)(ui->reader_pages - 1) : 0;
    uint32_t preview = (uint32_t)ui->nav_preview_page;
    epass_timeline_update(&ui->nav_timeline, duration, preview, true,
                          ((now / 450u) & 1u) != 0u, false, 0, 0);
    char number[24];
    snprintf(number, sizeof number, "%zu", ui->nav_preview_page + 1);
    lv_label_set_text(ui->nav_cursor_page, number);
    lv_obj_update_layout(ui->nav_root);
    lv_area_t area;
    lv_obj_get_coords(ui->nav_timeline.view, &area);
    int32_t x = epass_timeline_x(&area, preview, duration);
    int32_t width = lv_obj_get_width(ui->nav_cursor_page);
    int32_t left = epass_sx(ui->width, 20);
    int32_t right = ui->width - epass_sx(ui->width, 20);
    int32_t lx = x - width / 2;
    if (lx < left)
        lx = left;
    if (lx + width > right)
        lx = right - width;
    lv_obj_set_x(ui->nav_cursor_page, lx);
    hide(ui->nav_cursor_page, false);
}

static void nav_progress_step(ebook_ui_t *ui, int dir, uint32_t held_ms)
{
    if (!ui->engine || !ui->reader_pages || ui->page_pending)
        return;
    static const epass_ramp_tier_t short_tiers[] = {
        {0u, 1u}, {800u, 2u}, {1600u, 5u}, {2600u, 10u}
    };
    static const epass_ramp_tier_t medium_tiers[] = {
        {0u, 1u}, {800u, 3u}, {1600u, 8u}, {2600u, 20u}
    };
    static const epass_ramp_tier_t long_tiers[] = {
        {0u, 1u}, {800u, 5u}, {1600u, 12u}, {2600u, 30u}
    };
    const epass_ramp_tier_t *tiers = short_tiers;
    size_t tier_count = sizeof short_tiers / sizeof short_tiers[0];
    if (ui->reader_pages > 600) {
        tiers = long_tiers;
    } else if (ui->reader_pages > 200) {
        tiers = medium_tiers;
    }
    unsigned step = epass_ramp_step(tiers, tier_count, held_ms);
    uint32_t duration = ui->reader_pages > 1 ? (uint32_t)(ui->reader_pages - 1) : 0;
    uint32_t next = epass_timeline_move((uint32_t)ui->nav_preview_page, duration, dir, step);
    ui->nav_preview_page = (size_t)next;
    nav_update_cursor(ui, lv_tick_get());
}

static void nav_enter_progress_edit(ebook_ui_t *ui)
{
    if (!ui->engine || ui->page_pending)
        return;
    ui->nav_mode = NAV_PROGRESS_EDIT;
    ui->nav_focus = NAV_BTN_PROGRESS;
    epass_adjust_cancel(&ui->nav_adjust);
    ui->nav_preview_page = ui->reader_current;
    nav_set_focus(ui);
    nav_refresh_actual(ui);
    nav_update_cursor(ui, lv_tick_get());
}

static void nav_exit_progress_edit(ebook_ui_t *ui)
{
    if (ui->nav_mode != NAV_PROGRESS_EDIT)
        return;
    epass_adjust_cancel(&ui->nav_adjust);
    ui->nav_mode = NAV_CONSOLE;
    ui->nav_preview_page = ui->reader_current;
    ui->nav_focus = NAV_BTN_PROGRESS;
    nav_hide_cursor(ui);
    nav_set_focus(ui);
    nav_refresh_actual(ui);
}

static void nav_open(ebook_ui_t *ui)
{
    if (!ui->engine || ui->page_pending)
        return;
    ui->nav_mode = NAV_CONSOLE;
    ui->nav_focus = NAV_BTN_PROGRESS;
    ui->nav_preview_page = ui->reader_current;
    ui->page_held = HAL_KEY_COUNT;
    epass_adjust_cancel(&ui->nav_adjust);
    ui->reader_enter_down = false;
    ui->reader_enter_long_fired = false;
    hide(ui->nav_root, false);
    nav_hide_cursor(ui);
    nav_set_focus(ui);
    nav_refresh_actual(ui);
}

static void nav_close(ebook_ui_t *ui)
{
    ui->nav_mode = NAV_HIDDEN;
    ui->nav_focus = NAV_BTN_PROGRESS;
    ui->nav_preview_page = ui->reader_current;
    epass_adjust_cancel(&ui->nav_adjust);
    ui->reader_enter_down = false;
    ui->reader_enter_long_fired = false;
    hide(ui->nav_root, true);
    nav_hide_cursor(ui);
    reset_input(ui);
}

static void open_quick_menu(ebook_ui_t *ui)
{
    const char *items[] = {tr(ui, "添加书签", "Add bookmark")};
    ui->reader_enter_long_fired = true;
    ui->reader_enter_down = false;
    ui->reader_quick_swallow_release = true;
    epass_popup_menu_open(&ui->popup, tr(ui, "快捷操作", "Quick actions"), NULL,
                          items, 1, 0, 0, POPUP_QUICK);
}

static void open_image_picker(ebook_ui_t *ui)
{
    if (!ui->engine || ui->page_pending)
        return;
    size_t count = ebook_engine_page_image_count(ui->engine);
    if (!count) {
        toast_show(ui, tr(ui, "当前页没有可查看的图片", "No viewable image on this page"));
        lv_obj_move_foreground(ui->reader_toast);
        return;
    }
    size_t shown = count < EPASS_POPUP_MAX_ITEMS ? count : EPASS_POPUP_MAX_ITEMS;
    char labels[EPASS_POPUP_MAX_ITEMS][32];
    const char *items[EPASS_POPUP_MAX_ITEMS];
    for (size_t i = 0; i < shown; ++i) {
        snprintf(labels[i], sizeof labels[i], tr(ui, "图片 %zu", "Image %zu"), i + 1);
        items[i] = labels[i];
    }
    char title[80];
    snprintf(title, sizeof title, tr(ui, "选择图片（共 %zu 张）", "Choose image (%zu)"), count);
    epass_popup_menu_open(&ui->popup, title, NULL, items, shown, 0, 0, POPUP_IMAGE_LIST);
}

static void close_image_view(ebook_ui_t *ui)
{
    ui->image_view_open = false;
    lv_image_set_src(ui->image_view_image, NULL);
    hide(ui->image_view_root, true);
    reset_input(ui);
}

static void open_image_viewer(ebook_ui_t *ui, size_t index)
{
    if (!ui->engine || ui->page_pending)
        return;
    size_t pixels = (size_t)ui->width * (size_t)ui->height;
    if (!ui->image_view_pixels || ui->image_view_pixel_count < pixels) {
        uint16_t *grown = realloc(ui->image_view_pixels, pixels * 2u);
        if (!grown) {
            toast_show(ui, tr(ui, "内存不足，无法显示图片", "Not enough memory for image"));
            lv_obj_move_foreground(ui->reader_toast);
            return;
        }
        ui->image_view_pixels = grown;
        ui->image_view_pixel_count = pixels;
    }
    ebook_result_t result = ebook_engine_render_page_image(
        ui->engine, index, ui->image_view_pixels, ui->image_view_pixel_count,
        ui->width, ui->height);
    if (result != EBOOK_OK) {
        toast_show(ui, tr(ui, "无法显示这张图片", "Cannot show this image"));
        lv_obj_move_foreground(ui->reader_toast);
        return;
    }
    memset(&ui->image_view_dsc, 0, sizeof ui->image_view_dsc);
    ui->image_view_dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    ui->image_view_dsc.header.cf = LV_COLOR_FORMAT_RGB565;
    ui->image_view_dsc.header.w = (uint32_t)ui->width;
    ui->image_view_dsc.header.h = (uint32_t)ui->height;
    ui->image_view_dsc.header.stride = (uint32_t)ui->width * 2u;
    ui->image_view_dsc.data_size = (uint32_t)pixels * 2u;
    ui->image_view_dsc.data = (const uint8_t *)ui->image_view_pixels;
    nav_close(ui);
    lv_image_set_src(ui->image_view_image, &ui->image_view_dsc);
    ui->image_view_open = true;
    hide(ui->image_view_root, false);
}

static void nav_activate(ebook_ui_t *ui)
{
    switch (ui->nav_focus) {
    case NAV_BTN_PROGRESS:
        nav_enter_progress_edit(ui);
        break;
    case NAV_BTN_TOC:
        nav_close(ui);
        open_toc(ui);
        break;
    case NAV_BTN_BOOKMARKS:
        nav_close(ui);
        open_bookmarks(ui);
        break;
    case NAV_BTN_IMAGE:
        open_image_picker(ui);
        break;
    case NAV_BTN_SETTINGS:
        nav_close(ui);
        ui->settings_return = VIEW_READER;
        ui->selected = 0;
        (void)save_reader_progress(ui);
        enter_picker(ui, VIEW_SETTINGS);
        break;
    case NAV_BTN_DETAILS:
        nav_close(ui);
        open_details(ui);
        break;
    default:
        break;
    }
}

static void handle_nav_key(ebook_ui_t *ui, const hal_input_event_t *event)
{
    uint32_t now = lv_tick_get();
    if (ui->nav_mode == NAV_CONSOLE) {
        if (event->key == HAL_KEY_1 || event->key == HAL_KEY_2) {
            if (!event->pressed)
                return;
            int dir = event->key == HAL_KEY_1 ? -1 : 1;
            ui->nav_focus = (unsigned)(((int)ui->nav_focus + NAV_BTN_COUNT + dir) % NAV_BTN_COUNT);
            nav_set_focus(ui);
        } else if (event->key == HAL_KEY_3) {
            if (event->pressed)
                nav_activate(ui);
        } else if (event->key == HAL_KEY_4) {
            if (event->pressed)
                nav_close(ui);
        }
        return;
    }
    if (ui->nav_mode != NAV_PROGRESS_EDIT || ui->page_pending)
        return;
    if (event->key == HAL_KEY_1 || event->key == HAL_KEY_2) {
        int dir = event->key == HAL_KEY_1 ? -1 : 1;
        if (event->pressed) {
            if (!event->repeat && ui->nav_adjust.dir == 0)
                epass_adjust_begin(&ui->nav_adjust, dir, now);
        } else if (ui->nav_adjust.dir == dir) {
            bool was_repeated = ui->nav_adjust.repeated;
            epass_adjust_release_t result = epass_adjust_end(&ui->nav_adjust, dir, now);
            if (result == EPASS_ADJUST_SHORT ||
                (result == EPASS_ADJUST_LONG && !was_repeated))
                nav_progress_step(ui, dir, 0);
            if (result != EPASS_ADJUST_NONE && ui->nav_preview_page != ui->reader_current)
                reader_request_page(ui, ui->nav_preview_page);
        }
    } else if (event->key == HAL_KEY_3 || event->key == HAL_KEY_4) {
        if (event->pressed)
            nav_exit_progress_edit(ui);
    }
}

static void nav_tick(ebook_ui_t *ui, uint32_t now)
{
    if (ui->nav_mode != NAV_PROGRESS_EDIT)
        return;
    if (!ui->page_pending && ui->nav_adjust.dir) {
        uint32_t held = 0;
        if (epass_adjust_poll_ex(&ui->nav_adjust, now, 160u, &held))
            nav_progress_step(ui, ui->nav_adjust.dir, held);
    }
    nav_update_cursor(ui, now);
}

static void reader_enter_tick(ebook_ui_t *ui, uint32_t now)
{
    if (!ui->reader_enter_down || ui->reader_enter_long_fired || ui->page_pending ||
        !ui->engine)
        return;
    if ((int32_t)(now - ui->reader_enter_down_at) >= (int32_t)EPASS_KEY_HOLD_MS)
        open_quick_menu(ui);
}

/* ---------- recent/library lookups ---------- */

static int file_index_for_recent(ebook_ui_t *ui, const ebook_recent_t *item)
{
    if (!epass_catalog_find(&ui->browse_model.catalog, item->name))
        return -1;
    char path[PATH_MAX];
    ebook_book_id_t id;
    if (!book_path_from_name(item->name, path, sizeof path) ||
        !ebook_book_id_from_path(path, &id))
        return -1;
    return id.bytes == item->bytes && id.mtime == item->mtime ? 0 : -1;
}

static void open_library_index(ebook_ui_t *ui, size_t index, bool restart)
{
    if (index >= ui->browse_model.files.count)
        return;
    char path[PATH_MAX];
    if (!book_path_from_name(ui->browse_model.files.names[index], path, sizeof path)) {
        report_open_error(ui, EBOOK_ERR_ARGUMENT);
        return;
    }
    request_open(ui, path, ui->view, index, false, restart);
}

static void open_recent_index(ebook_ui_t *ui, size_t index, bool restart)
{
    if (index >= ui->recent.count)
        return;
    ebook_recent_t item = ui->recent.items[index];
    int file_index = file_index_for_recent(ui, &item);
    if (file_index < 0) {
        ebook_recent_remove(&ui->recent, index);
        ebook_recent_save(&ui->recent);
        ui->selected = 0;
        refresh_picker(ui);
        lv_label_set_text(ui->picker.status,
                          tr(ui, "文件已变更或不存在", "File changed or is missing"));
        return;
    }
    char path[PATH_MAX];
    if (!book_path_from_name(item.name, path, sizeof path)) {
        report_open_error(ui, EBOOK_ERR_ARGUMENT);
        return;
    }
    request_open(ui, path, VIEW_RECENT, index, false, restart);
}

static void open_last_book(ebook_ui_t *ui)
{
    if (!ui->recent.count) {
        home_default_status(ui);
        lv_label_set_text(ui->home_status, tr(ui, "暂无阅读记录", "No recent books"));
        return;
    }
    while (ui->recent.count) {
        ebook_recent_t item = ui->recent.items[0];
        int file_index = file_index_for_recent(ui, &item);
        if (file_index >= 0) {
            char path[PATH_MAX];
            if (book_path_from_name(item.name, path, sizeof path))
                request_open(ui, path, VIEW_HOME, 0, false, false);
            return;
        }
        ebook_recent_remove(&ui->recent, 0);
        ebook_recent_save(&ui->recent);
    }
    home_default_status(ui);
    lv_label_set_text(ui->home_status,
                      tr(ui, "阅读记录已失效，请重新选择", "Recent books are no longer available"));
}

/* ---------- popup / confirm / prompt results ---------- */

static void handle_popup_result(ebook_ui_t *ui, epass_dialog_result_t result)
{
    if (result < EPASS_DIALOG_ITEM_BASE)
        return;
    int index = (int)result - EPASS_DIALOG_ITEM_BASE;
    if (ui->popup.tag == POPUP_BOOK_LIST) {
        if (index == 0) {
            if (ui->view == VIEW_RECENT)
                open_recent_index(ui, ui->selected, false);
            else
                open_library_index(ui, ui->selected, false);
        } else if (index == 1) {
            if (ui->view == VIEW_RECENT)
                open_recent_index(ui, ui->selected, true);
            else
                open_library_index(ui, ui->selected, true);
        }
    } else if (ui->popup.tag == POPUP_BOOKMARKS) {
        if (index == 0)
            bookmark_jump(ui, ui->selected);
        else if (index == 1)
            confirm_delete_bookmark(ui);
        else if (index == 2)
            refresh_picker(ui);
    } else if (ui->popup.tag == POPUP_READER) {
        switch (index) {
        case 0: open_toc(ui); break;
        case 1: add_bookmark(ui); break;
        case 2: open_bookmarks(ui); break;
        case 3: open_jump_prompt(ui); break;
        case 4:
            ui->settings_return = VIEW_READER;
            ui->selected = 0;
            (void)save_reader_progress(ui);
            enter_picker(ui, VIEW_SETTINGS);
            break;
        case 5: open_details(ui); break;
        case 6: leave_reader(ui); break;
        default: break;
        }
    } else if (ui->popup.tag == POPUP_QUICK) {
        if (index == 0)
            add_bookmark(ui);
    } else if (ui->popup.tag == POPUP_IMAGE_LIST) {
        open_image_viewer(ui, (size_t)index);
    }
}

static void handle_confirm_result(ebook_ui_t *ui, epass_dialog_result_t result)
{
    if (ui->confirm.tag != CONFIRM_DELETE_BOOKMARK ||
        result != EPASS_DIALOG_CONFIRM)
        return;
    bool removed = ebook_bookmark_remove(&ui->progress, (int)ui->selected);
    if (!removed)
        return;
    bool saved = save_reader_progress(ui);
    if (ui->progress.bookmark_count <= 0) {
        show_reader(ui);
        if (saved)
            toast_show(ui, tr(ui, "书签已删除", "Bookmark deleted"));
        else
            toast_show(ui, tr(ui, "书签已删除，但保存失败", "Bookmark removed, but saving failed"));
        return;
    }
    if (ui->selected >= (size_t)ui->progress.bookmark_count)
        ui->selected = (size_t)ui->progress.bookmark_count - 1;
    refresh_picker(ui);
    lv_label_set_text(ui->picker.status, saved
                                             ? tr(ui, "书签已删除", "Bookmark deleted")
                                             : tr(ui, "保存失败，请检查存储卡", "Save failed; check the card"));
}

static void handle_prompt_event(ebook_ui_t *ui, const hal_input_event_t *event)
{
    epass_edit_result_t result = epass_editor_event(&ui->editor, event, lv_tick_get());
    if (result == EPASS_EDIT_CHANGED) {
        refresh_prompt(ui);
        return;
    }
    if (result != EPASS_EDIT_SAVE && result != EPASS_EDIT_CANCEL)
        return;
    int kind = ui->prompt_kind;
    int option = ui->editing_option;
    int value = ui->editor.value;
    char pending[PATH_MAX];
    ebook_view_t pending_return = ui->pending_return;
    size_t pending_row = ui->pending_row;
    bool pending_external = ui->pending_external;
    if (kind == PROMPT_RESUME)
        snprintf(pending, sizeof pending, "%s", ui->pending_path);
    hide_prompt(ui);
    epass_key_indicator_clear(&ui->indicator);
    if (kind == PROMPT_SETTING) {
        if (result == EPASS_EDIT_SAVE)
            commit_setting(ui, option, value);
    } else if (kind == PROMPT_RESUME) {
        if (result == EPASS_EDIT_SAVE)
            open_book_now(ui, pending, pending_return, pending_row, pending_external, value == 1);
    } else if (kind == PROMPT_JUMP && result == EPASS_EDIT_SAVE) {
        reader_request_page(ui, (size_t)value);
        show_reader(ui);
    }
}

/* ---------- list input ---------- */

static void list_activate(ebook_ui_t *ui)
{
    switch (ui->view) {
    case VIEW_LIBRARY:
        if (ui->selected < ui->browse_model.files.count && ebook_row_is_dir(ui, ui->selected)) {
            char dir[PATH_MAX];
            snprintf(dir, sizeof dir, "%s", ui->browse_model.files.names[ui->selected]);
            size_t dl = strlen(dir);
            if (dl && dir[dl - 1] == '/')
                dir[dl - 1] = 0;
            if (!ebook_view_enter(ui, dir)) {
                lv_label_set_text(ui->picker.status,
                                  tr(ui, "无法打开目录", "Cannot open folder"));
                break;
            }
            refresh_picker(ui);
        } else
            open_library_index(ui, ui->selected, false);
        break;
    case VIEW_RECENT: open_recent_index(ui, ui->selected, false); break;
    case VIEW_SETTINGS:
        if (ui->engine && ui->page_pending)
            lv_label_set_text(ui->picker.status,
                              tr(ui, "正在应用版式，请稍候", "Applying layout; please wait"));
        else
            open_setting_editor(ui);
        break;
    case VIEW_TOC:
        if (ui->engine && ebook_engine_go_to_toc(ui->engine, ui->selected) == EBOOK_OK) {
            size_t page = ebook_engine_current_page(ui->engine);
            reader_request_page(ui, page);
            show_reader(ui);
        } else {
            lv_label_set_text(ui->picker.status, tr(ui, "无法跳转到该章节", "Cannot open this chapter"));
        }
        break;
    case VIEW_BOOKMARKS: bookmark_jump(ui, ui->selected); break;
    default: break;
    }
}

static void list_long_action(ebook_ui_t *ui)
{
    if (ui->view == VIEW_LIBRARY) {
        if (ui->selected >= ui->browse_model.files.count)
            return;
        if (ebook_row_is_dir(ui, ui->selected))
            open_directory_details(ui);
        else
            open_book_list_popup(ui);
    } else if (ui->view == VIEW_RECENT)
        open_book_list_popup(ui);
    else if (ui->view == VIEW_BOOKMARKS)
        open_bookmark_popup(ui);
}

static bool list_has_long_action(const ebook_ui_t *ui)
{
    return ui->view == VIEW_LIBRARY || ui->view == VIEW_RECENT ||
           ui->view == VIEW_BOOKMARKS;
}

static void list_move(ebook_ui_t *ui, int dir)
{
    size_t count = picker_count(ui);
    if (!count)
        return;
    int n = (int)count;
    ui->selected = (size_t)(((int)ui->selected + dir + n) % n);
    refresh_picker(ui);
}

static void feedback_list(ebook_ui_t *ui, const hal_input_event_t *event)
{
    int dir = event->key == HAL_KEY_1 ? -1 : event->key == HAL_KEY_2 ? 1 : 0;
    const char *short_action, *long_action = NULL;
    if (dir)
        short_action = dir < 0 ? "上一项" : "下一项";
    else if (event->key == HAL_KEY_4)
        short_action = "返回";
    else if (ui->view == VIEW_SETTINGS)
        short_action = "修改";
    else if (ui->view == VIEW_TOC || ui->view == VIEW_BOOKMARKS)
        short_action = "跳转";
    else
        short_action = "阅读";
    if (event->key == HAL_KEY_3 && list_has_long_action(ui))
        long_action = ui->view == VIEW_BOOKMARKS ? "删除书签" : "操作";
    feedback(ui, event, short_action, long_action);
}

/* ---------- key routing ---------- */

static void handle_reader_key(ebook_ui_t *ui, const hal_input_event_t *event)
{
    if (event->repeat)
        return;
    if (ui->leave_after_render)
        return;
    if (ui->nav_mode != NAV_HIDDEN) {
        handle_nav_key(ui, event);
        return;
    }
    if (ui->reader_enter_down && event->key != HAL_KEY_3) {
        ui->reader_enter_down = false;
        ui->reader_enter_long_fired = false;
    }
    bool is_dir = event->key == HAL_KEY_1 || event->key == HAL_KEY_2;
    if (is_dir && !event->pressed) {
        if (ui->page_held == event->key)
            ui->page_held = HAL_KEY_COUNT;
        return;
    }
    if (event->key == HAL_KEY_4 && event->pressed) {
        if (ui->open_pending) {
            ui->leave_after_render = true;
            toast_show(ui, tr(ui, "正在完成打开，随后返回", "Finishing open, then returning"));
            return;
        }
        if (!ui->engine)
            return;
        if (ui->page_pending) {
            /* Never touch the engine while the worker owns it. Finish the
             * current page, then leave from the UI tick. */
            ui->leave_after_render = true;
            toast_show(ui, tr(ui, "正在完成当前页，随后返回", "Finishing this page, then returning"));
            return;
        }
        ui->page_held = HAL_KEY_COUNT;
        leave_reader(ui);
        return;
    }
    if (ui->page_pending || !ui->engine)
        return;
    uint32_t now = lv_tick_get();
    if (is_dir) {
        if (!event->pressed)
            return;
        int dir = event->key == HAL_KEY_1 ? -1 : 1;
        size_t target;
        if (dir < 0) {
            if (ui->reader_current == 0) {
                toast_show(ui, tr(ui, "已经是第一页", "Already at the first page"));
                return;
            }
            target = ui->reader_current - 1;
        } else {
            if (ui->reader_current + 1 >= ui->reader_pages) {
                toast_show(ui, tr(ui, "已经是最后一页", "Already at the last page"));
                return;
            }
            target = ui->reader_current + 1;
        }
        ui->page_held = event->key;
        ui->page_repeat_at = now + EPASS_KEY_HOLD_MS;
        reader_request_page(ui, target);
        return;
    }
    if (event->key == HAL_KEY_3) {
        if (event->pressed) {
            ui->reader_enter_down = true;
            ui->reader_enter_long_fired = false;
            ui->reader_enter_down_at = now;
            ui->page_held = HAL_KEY_COUNT;
        } else if (ui->reader_enter_down) {
            bool was_long = ui->reader_enter_long_fired;
            ui->reader_enter_down = false;
            ui->reader_enter_long_fired = false;
            if (!was_long)
                nav_open(ui);
        }
        return;
    }
}

static void handle_home_key(ebook_ui_t *ui, const hal_input_event_t *event)
{
    if (event->repeat)
        return;
    int dir = event->key == HAL_KEY_1 ? -1 : event->key == HAL_KEY_2 ? 1 : 0;
    if (dir) {
        if (!event->pressed)
            return;
        ui->tile = (ui->tile + HOME_COUNT + (unsigned)dir) % HOME_COUNT;
        home_default_status(ui);
        focus_tile(ui);
        return;
    }
    if (!event->pressed)
        return;
    if (event->key == HAL_KEY_4) {
        ui->should_exit = true;
        return;
    }
    if (event->key != HAL_KEY_3)
        return;
    switch (ui->tile) {
    case HOME_LIBRARY:
        ui->selected = 0;
        enter_picker(ui, VIEW_LIBRARY);
        break;
    case HOME_RECENT:
        ui->selected = 0;
        enter_picker(ui, VIEW_RECENT);
        break;
    case HOME_LAST: open_last_book(ui); break;
    case HOME_SETTINGS:
        ui->settings_return = VIEW_HOME;
        ui->selected = 0;
        enter_picker(ui, VIEW_SETTINGS);
        break;
    default: break;
    }
}

void ebook_ui_handle_key(ebook_ui_t *ui, const hal_input_event_t *event)
{
    if (!ui || !event || event->key < HAL_KEY_1 || event->key > HAL_KEY_4)
        return;
    int dir = event->key == HAL_KEY_1 ? -1 : event->key == HAL_KEY_2 ? 1 : 0;
    if (ui->reader_quick_swallow_release && event->key == HAL_KEY_3 && !event->pressed) {
        ui->reader_quick_swallow_release = false;
        return;
    }
    if (ui->image_view_open) {
        if (event->key == HAL_KEY_4 && event->pressed)
            close_image_view(ui);
        return;
    }

    if (ui->details.visible) {
        feedback(ui, event, dir ? "滚动" : "返回", dir ? "连续滚动" : NULL);
        epass_details_handle_event(&ui->details, event);
        return;
    }
    if (ui->confirm.visible) {
        feedback(ui, event, dir ? "切换" : event->key == HAL_KEY_3 ? "确认" : "取消", NULL);
        epass_dialog_result_t result = epass_confirm_handle_event(&ui->confirm, event);
        if (result == EPASS_DIALOG_CONFIRM || result == EPASS_DIALOG_CANCEL)
            handle_confirm_result(ui, result);
        return;
    }
    if (ui->popup.visible) {
        feedback(ui, event, dir ? "选择" : event->key == HAL_KEY_3 ? "确认" : "关闭", NULL);
        epass_dialog_result_t result = epass_popup_menu_handle_event(&ui->popup, event);
        if (result >= EPASS_DIALOG_ITEM_BASE || result == EPASS_DIALOG_CANCEL)
            handle_popup_result(ui, result);
        return;
    }
    if (ui->prompt_kind != PROMPT_NONE) {
        feedback(ui, event, dir ? "切换" : event->key == HAL_KEY_3 ? "确认" : "取消", NULL);
        handle_prompt_event(ui, event);
        return;
    }

    if (ui->view == VIEW_HOME) {
        feedback(ui, event, dir ? "选择" : event->key == HAL_KEY_3 ? "打开" : "退出", NULL);
        handle_home_key(ui, event);
        return;
    }
    if (ui->view == VIEW_READER) {
        handle_reader_key(ui, event);
        return;
    }

    feedback_list(ui, event);
    if (event->repeat) {
        if (ui->view == VIEW_LIBRARY && dir)
            list_move(ui, dir * EPASS_BROWSE_REPEAT_STEP);
        return;
    }
    if (event->key == HAL_KEY_3) {
        if (event->pressed) {
            ui->enter_down = true;
            ui->enter_long_fired = false;
            ui->enter_down_at = lv_tick_get();
        } else if (ui->enter_down) {
            bool was_long = ui->enter_long_fired;
            ui->enter_down = false;
            ui->enter_long_fired = false;
            if (!was_long)
                list_activate(ui);
        }
        return;
    }
    ui->enter_down = false;
    if (event->key == HAL_KEY_4) {
        if (event->pressed) {
            if (ui->view == VIEW_LIBRARY && ui->browse_model.browse_dir[0] && ebook_view_up(ui))
                refresh_picker(ui);
            else
                leave_picker(ui);
        }
        return;
    }
    if (event->pressed && dir)
        list_move(ui, dir);
}

/* ---------- construction / destruction ---------- */

static lv_font_t *load_font(int pixel_size)
{
    if (pixel_size < 6)
        pixel_size = 6;
    if (access(FONT_BODY_PATH, R_OK) != 0)
        return NULL;
    return lv_freetype_font_create(FONT_BODY_PATH, LV_FREETYPE_FONT_RENDER_MODE_BITMAP,
                                   (uint32_t)pixel_size, LV_FREETYPE_FONT_STYLE_NORMAL);
}

static bool accept_book(const char *name, void *user)
{
    (void)user;
    const char *dot = strrchr(name, '.');
    return dot && (!strcasecmp(dot, ".epub") || !strcasecmp(dot, ".txt"));
}

static void create_home(ebook_ui_t *ui)
{
    int w = ui->width, h = ui->height;
    ui->home = epass_panel(lv_screen_active(), 0, 0, w, h, 0, EPASS_COL_BG_HOME);
    epass_caption(ui->home, ui->title, EPASS_COL_TEXT, epass_sx(w, 18), epass_sy(h, 18),
                  epass_sx(w, 324), epass_sy(h, 36), tr(ui, "电子书", "Books"));
    epass_caption(ui->home, ui->small, EPASS_COL_SUBTEXT, epass_sx(w, 18), epass_sy(h, 56),
                  epass_sx(w, 324), epass_sy(h, 24),
                  tr(ui, "本地书库 · EPUB / TXT", "Local library · EPUB / TXT"));
    const char *names[][2] = {{"书架", "Library"}, {"最近阅读", "Recent"},
                              {"继续阅读", "Continue"}, {"设置", "Settings"}};
    int tw = epass_sx(w, 153), th = epass_sy(h, 146);
    for (unsigned i = 0; i < HOME_COUNT; ++i) {
        int x = epass_sx(w, 20 + 167 * (int)(i % 2));
        int y = epass_sy(h, 92 + 160 * (int)(i / 2));
        lv_obj_t *tile = epass_panel(ui->home, x, y, tw, th, epass_sx(w, 12), EPASS_COL_TILE);
        lv_obj_set_style_border_color(tile, lv_color_hex(EPASS_COL_ACCENT), 0);
        lv_obj_add_event_cb(tile, draw_home_icon, LV_EVENT_DRAW_MAIN, (void *)(uintptr_t)i);
        ui->tiles[i] = tile;
        lv_obj_t *title = epass_caption(tile, ui->body, EPASS_COL_TEXT, 0, 0, tw - 8, th / 4,
                                        names[i][ui->zh ? 0 : 1]);
        lv_obj_set_style_text_align(title, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_align(title, LV_ALIGN_TOP_MID, 0, epass_sy(h, 109));
    }
    ui->home_status = epass_caption(ui->home, ui->small, EPASS_COL_SUBTEXT, epass_sx(w, 18),
                                    epass_sy(h, 580), epass_sx(w, 324), epass_sy(h, 30), "");
}

static void create_picker(ebook_ui_t *ui)
{
    int w = ui->width, h = ui->height;
    epass_picker_init(&ui->picker, lv_screen_active(), w, h, tr(ui, "书架", "Library"),
                      ui->body, ui->small);
    epass_browse_view_attach(&ui->browse, &ui->picker);
    for (int i = 0; i < SET_COUNT; ++i) {
        lv_obj_t *value = epass_caption(ui->picker.row[i], ui->body, EPASS_COL_ACCENT,
                                        epass_sx(w, 155), epass_sy(h, 4),
                                        epass_sx(w, 169), epass_sy(h, 29), "");
        lv_obj_set_style_text_align(value, LV_TEXT_ALIGN_RIGHT, 0);
        ui->option_values[i] = value;
    }
}

static void create_reader(ebook_ui_t *ui)
{
    int w = ui->width, h = ui->height;
    ui->reader_root = epass_panel(lv_screen_active(), 0, 0, w, h, 0, EPASS_COL_BG_LIST);
    ui->reader_image = lv_image_create(ui->reader_root);
    lv_obj_set_pos(ui->reader_image, 0, 0);
    lv_obj_set_size(ui->reader_image, ui->reader_w, ui->reader_h);
    lv_image_set_inner_align(ui->reader_image, LV_IMAGE_ALIGN_CONTAIN);
    lv_obj_add_flag(ui->reader_image, LV_OBJ_FLAG_HIDDEN);

    ui->placeholder = epass_panel(ui->reader_root, 0, 0, ui->reader_w, ui->reader_h, 0, 0xf8f4e8);
    int icon = epass_sx(w, 88);
    ui->placeholder_icon = lv_obj_create(ui->placeholder);
    lv_obj_set_size(ui->placeholder_icon, icon, icon);
    lv_obj_set_style_radius(ui->placeholder_icon, epass_sx(w, 18), 0);
    lv_obj_set_style_border_width(ui->placeholder_icon, 0, 0);
    lv_obj_set_style_pad_all(ui->placeholder_icon, 0, 0);
    lv_obj_set_style_bg_opa(ui->placeholder_icon, LV_OPA_COVER, 0);
    lv_obj_remove_flag(ui->placeholder_icon, LV_OBJ_FLAG_SCROLLABLE);
    int cy = ui->reader_h * 43 / 100;
    lv_obj_set_pos(ui->placeholder_icon, (w - icon) / 2, cy - icon / 2);
    lv_obj_add_event_cb(ui->placeholder_icon, draw_placeholder_icon, LV_EVENT_DRAW_MAIN, NULL);
    ui->placeholder_label = epass_caption(ui->placeholder, ui->body, EPASS_COL_MUTED, 0,
                                          cy + epass_sy(h, 52), w, epass_sy(h, 32), "");
    lv_obj_set_style_text_align(ui->placeholder_label, LV_TEXT_ALIGN_CENTER, 0);
    ui->placeholder_bar = lv_bar_create(ui->placeholder);
    lv_obj_set_size(ui->placeholder_bar, epass_sx(w, 160), epass_sy(h, 4));
    lv_obj_set_pos(ui->placeholder_bar, (w - epass_sx(w, 160)) / 2, cy + epass_sy(h, 101));
    lv_bar_set_range(ui->placeholder_bar, 0, 100);
    lv_bar_set_value(ui->placeholder_bar, 0, LV_ANIM_OFF);
    lv_obj_set_style_radius(ui->placeholder_bar, 2, LV_PART_MAIN);
    lv_obj_set_style_radius(ui->placeholder_bar, 2, LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(ui->placeholder_bar, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(ui->placeholder_bar, LV_OPA_COVER, LV_PART_INDICATOR);
    ui->placeholder_hint = epass_caption(ui->placeholder, ui->small, EPASS_COL_MUTED, 0,
                                         cy + epass_sy(h, 120), w, epass_sy(h, 28), "");
    lv_obj_set_style_text_align(ui->placeholder_hint, LV_TEXT_ALIGN_CENTER, 0);

    int toast_w = epass_sx(w, 296), toast_h = epass_sy(h, 32);
    ui->reader_toast = epass_panel(ui->reader_root, (w - toast_w) / 2,
                                   ui->reader_h - epass_sy(h, 48), toast_w, toast_h,
                                   epass_sx(w, 12), EPASS_COL_CARD);
    ui->reader_toast_label = epass_caption(ui->reader_toast, ui->small, EPASS_COL_TEXT,
                                           epass_sx(w, 8), epass_sy(h, 5),
                                           toast_w - epass_sx(w, 16), epass_sy(h, 24), "");
    lv_obj_set_style_text_align(ui->reader_toast_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_add_flag(ui->reader_toast, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *status = epass_panel(ui->reader_root, 0, ui->reader_h, w, ui->status_h, 0,
                                   EPASS_COL_HEADER);
    ui->reader_progress = lv_bar_create(status);
    lv_obj_set_pos(ui->reader_progress, 0, 0);
    lv_obj_set_size(ui->reader_progress, w, epass_sy(h, 2) > 0 ? epass_sy(h, 2) : 1);
    lv_bar_set_range(ui->reader_progress, 0, 100);
    lv_obj_set_style_radius(ui->reader_progress, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(ui->reader_progress, 0, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(ui->reader_progress, lv_color_hex(0x2c3440), LV_PART_MAIN);
    lv_obj_set_style_bg_color(ui->reader_progress, lv_color_hex(0x62a0ea), LV_PART_INDICATOR);
    int title_w = epass_sx(w, 232);
    ui->reader_title = epass_caption(status, ui->body, EPASS_COL_TEXT, epass_sx(w, 14),
                                     epass_sy(h, 7), title_w, epass_sy(h, 26), "");
    ui->reader_count = epass_caption(status, ui->small, EPASS_COL_SUBTEXT,
                                     epass_sx(w, 252), epass_sy(h, 9),
                                     epass_sx(w, 96), epass_sy(h, 24), "");
    lv_obj_set_style_text_align(ui->reader_count, LV_TEXT_ALIGN_RIGHT, 0);

    /* Navigator v4: full-width flat console covering the bottom 140 px. */
    const lv_font_t *nav_font = ui->font_small16 ? ui->font_small16 : ui->small;
    int nav_h = epass_sy(h, 140);
    ui->nav_root = epass_panel(ui->reader_root, 0, h - nav_h, w, nav_h, 0,
                               EPASS_COL_BG_LIST);
    lv_obj_set_style_border_width(ui->nav_root, 0, 0);
    lv_obj_remove_flag(ui->nav_root, LV_OBJ_FLAG_SCROLLABLE);
    ui->nav_current_page = epass_caption(ui->nav_root, ui->body, EPASS_COL_TEXT,
                                         epass_sx(w, 20), epass_sy(h, 12),
                                         epass_sx(w, 230), epass_sy(h, 28), "");
    ui->nav_current_pct = epass_caption(ui->nav_root, nav_font, EPASS_COL_SUBTEXT,
                                        epass_sx(w, 260), epass_sy(h, 14),
                                        epass_sx(w, 80), epass_sy(h, 24), "");
    lv_obj_set_style_text_align(ui->nav_current_pct, LV_TEXT_ALIGN_RIGHT, 0);
    ui->nav_bar = lv_bar_create(ui->nav_root);
    lv_obj_set_pos(ui->nav_bar, epass_sx(w, 20), epass_sy(h, 62));
    lv_obj_set_size(ui->nav_bar, epass_sx(w, 320), epass_sy(h, 8));
    lv_bar_set_range(ui->nav_bar, 0, 100);
    lv_bar_set_value(ui->nav_bar, 0, LV_ANIM_OFF);
    lv_obj_set_style_radius(ui->nav_bar, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(ui->nav_bar, 0, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(ui->nav_bar, lv_color_hex(0x34404b), LV_PART_MAIN);
    lv_obj_set_style_bg_color(ui->nav_bar, lv_color_hex(0x3584e4), LV_PART_INDICATOR);
    ui->nav_cursor_page = epass_caption(ui->nav_root, ui->mini, EPASS_COL_TEXT, 0,
                                        epass_sy(h, 71), epass_sx(w, 60),
                                        epass_sy(h, 20), "");
    lv_obj_set_style_text_align(ui->nav_cursor_page, LV_TEXT_ALIGN_CENTER, 0);
    hide(ui->nav_cursor_page, true);
    epass_timeline_init(&ui->nav_timeline, ui->nav_root, epass_sx(w, 14),
                        epass_sy(h, 42), epass_sx(w, 332), epass_sy(h, 28), ui->mini);
    static const char *const nav_zh[NAV_BTN_COUNT] = {
        "进度", "目录", "书签", "图片", "设置", "详情"
    };
    static const char *const nav_en[NAV_BTN_COUNT] = {
        "Seek", "TOC", "Marks", "Image", "Setup", "Info"
    };
    for (int i = 0; i < NAV_BTN_COUNT; ++i) {
        int x = 20 + i * 54;
        ui->nav_buttons[i] = epass_panel(ui->nav_root, epass_sx(w, x),
                                         epass_sy(h, 96), epass_sx(w, 50),
                                         epass_sy(h, 34), 0, EPASS_COL_BTN);
        lv_obj_set_style_border_width(ui->nav_buttons[i], 0, 0);
        lv_obj_remove_flag(ui->nav_buttons[i], LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_t *caption = epass_caption(ui->nav_buttons[i], nav_font, EPASS_COL_TEXT,
                                         0, epass_sy(h, 5), epass_sx(w, 50),
                                         epass_sy(h, 24), tr(ui, nav_zh[i], nav_en[i]));
        lv_obj_set_style_text_align(caption, LV_TEXT_ALIGN_CENTER, 0);
    }
    hide(ui->nav_root, true);
    ui->image_view_root = epass_panel(ui->reader_root, 0, 0, w, h, 0, 0x000000);
    lv_obj_set_style_border_width(ui->image_view_root, 0, 0);
    lv_obj_remove_flag(ui->image_view_root, LV_OBJ_FLAG_SCROLLABLE);
    ui->image_view_image = lv_image_create(ui->image_view_root);
    lv_obj_set_pos(ui->image_view_image, 0, 0);
    lv_obj_set_size(ui->image_view_image, w, h);
    hide(ui->image_view_root, true);
    lv_obj_add_flag(ui->reader_root, LV_OBJ_FLAG_HIDDEN);
}

ebook_ui_t *ebook_ui_create(ebook_platform_t *platform, const char *initial_path)
{
    if (!platform || platform->width <= 0 || platform->height <= 0)
        return NULL;
    ebook_ui_t *ui = calloc(1, sizeof(*ui));
    if (!ui)
        return NULL;
    ui->platform = platform;
    ui->width = platform->width;
    ui->height = platform->height;
    ui->status_h = epass_sy(ui->height, 38);
    if (ui->status_h < 1)
        ui->status_h = 1;
    ui->reader_w = ui->width;
    ui->reader_h = ui->height - ui->status_h;
    if (ui->reader_h < 1) {
        free(ui);
        return NULL;
    }
    ui->dsc_current = -1;
    ui->dsc_next = 0;
    ui->tile = HOME_LIBRARY;
    ui->view = VIEW_HOME;
    ui->reader_return = VIEW_HOME;
    ui->settings_return = VIEW_HOME;
    ui->page_held = HAL_KEY_COUNT;
    ui->prompt_kind = PROMPT_NONE;
    ui->editing_option = -1;
    atomic_init(&ui->render_progress, 0);
    if (pthread_mutex_init(&ui->render_mu, NULL) != 0) {
        free(ui);
        return NULL;
    }
    if (pthread_cond_init(&ui->render_cv, NULL) != 0) {
        pthread_mutex_destroy(&ui->render_mu);
        free(ui);
        return NULL;
    }
    if (pthread_create(&ui->render_thread, NULL, render_worker_main, ui) != 0) {
        pthread_cond_destroy(&ui->render_cv);
        pthread_mutex_destroy(&ui->render_mu);
        free(ui);
        return NULL;
    }
    ui->render_worker_ready = true;
    (void)progress_writer_start(ui);

    ui->font = load_font(epass_sy(ui->height, 18));
    ui->mini = ui->font ? load_font(epass_sy(ui->height, 14)) : NULL;
    ui->title_font = ui->font ? load_font(epass_sy(ui->height, 22)) : NULL;
    ui->font_small16 = ui->font ? load_font(epass_sy(ui->height, 16)) : NULL;
    ui->font_large26 = ui->font ? load_font(epass_sy(ui->height, 26)) : NULL;
    ui->body = ui->font ? ui->font : LV_FONT_DEFAULT;
    ui->small = ui->mini ? ui->mini : ui->body;
    ui->title = ui->title_font ? ui->title_font : ui->body;
    ui->zh = ui->font != NULL;

    ebook_storage_prepare();
    ebook_prefs_load(&ui->prefs);
    ebook_platform_set_brightness(ui->prefs.brightness);
    lv_obj_set_style_bg_color(lv_screen_active(), lv_color_hex(EPASS_COL_BG_HOME), 0);
    lv_obj_set_style_bg_opa(lv_screen_active(), LV_OPA_COVER, 0);
    lv_obj_remove_flag(lv_screen_active(), LV_OBJ_FLAG_SCROLLABLE);

    create_home(ui);
    create_picker(ui);
    create_reader(ui);
    epass_choice_dialog_init(ui->width, ui->height, ui->body, ui->small,
                             &ui->prompt, &ui->prompt_title, &ui->prompt_value,
                             &ui->prompt_desc,
                             tr(ui, "1 / 2  选择    3  确认    4  取消",
                                "1 / 2  Select    3  OK    4  Cancel"));
    epass_popup_menu_init(&ui->popup, ui->width, ui->height, ui->body, ui->small);
    epass_confirm_init(&ui->confirm, ui->width, ui->height, ui->body, ui->small);
    epass_details_init(&ui->details, ui->width, ui->height, ui->body, ui->small);
    epass_key_indicator_init(&ui->indicator, ui->body, ui->small);

    epass_browse_model_init(&ui->browse_model);
    epass_catalog_scan_options_t scan = {.accept = accept_book};
    bool cached = epass_catalog_load(&ui->browse_model.catalog, EBOOK_DIR, EBOOK_DIR "/.ebook-index");
    bool scanned = epass_catalog_scan(&ui->browse_model.catalog, EBOOK_DIR, &scan);
    if (scanned)
        (void)epass_catalog_save(&ui->browse_model.catalog, EBOOK_DIR "/.ebook-index");
    ui->scan_failed = (!scanned && !cached) || !ebook_view_enter(ui, "");
    ebook_recent_load(&ui->recent);
    show_home(ui);
    if (initial_path)
        request_open(ui, initial_path, VIEW_HOME, 0, true, false);
    return ui;
}

void ebook_ui_destroy(ebook_ui_t *ui)
{
    if (!ui)
        return;
    render_worker_stop(ui);
    if (ui->open_done_engine) {
        ebook_engine_close(ui->open_done_engine);
        ui->open_done_engine = NULL;
    }
    free(ui->open_pixels);
    ui->open_pixels = NULL;
    if (ui->engine) {
        save_reader_progress(ui);
        if (ui->dsc_current >= 0)
            lv_image_cache_drop(&ui->page_dsc[ui->dsc_current]);
        ebook_engine_close(ui->engine);
        ui->engine = NULL;
    }
    progress_writer_stop(ui);
    free(ui->pixels);
    ui->pixels = NULL;
    epass_popup_menu_deinit(&ui->popup);
    epass_confirm_deinit(&ui->confirm);
    epass_details_deinit(&ui->details);
    epass_key_indicator_deinit(&ui->indicator);
    if (ui->prompt)
        lv_obj_delete(ui->prompt);
    lv_obj_clean(lv_screen_active());
    free(ui->image_view_pixels);
    ui->image_view_pixels = NULL;
    if (ui->mini)
        lv_freetype_font_delete(ui->mini);
    if (ui->title_font)
        lv_freetype_font_delete(ui->title_font);
    if (ui->font_small16)
        lv_freetype_font_delete(ui->font_small16);
    if (ui->font_large26)
        lv_freetype_font_delete(ui->font_large26);
    if (ui->font)
        lv_freetype_font_delete(ui->font);
    epass_browse_model_clear(&ui->browse_model);
    free(ui);
}

bool ebook_ui_should_exit(const ebook_ui_t *ui)
{
    return !ui || ui->should_exit;
}

void ebook_ui_tick(ebook_ui_t *ui, uint32_t now)
{
    if (!ui)
        return;
    if (ui->open_pending) {
        poll_open(ui);
        if (!ui->open_pending)
            return;
    }
    if (ui->engine && ui->page_pending) {
        if (ui->render_job_kind == 2)
            poll_style_loading(ui);
        else
            poll_loading(ui, now);
    }
    if (ui->engine && ui->leave_after_render && !ui->page_pending) {
        ui->leave_after_render = false;
        leave_reader(ui);
        return;
    }
    if (ui->engine)
        progress_autosave_tick(ui, now);
    epass_key_indicator_tick(&ui->indicator);
    if (ui->toast_until && (int32_t)(now - ui->toast_until) >= 0) {
        ui->toast_until = 0;
        hide(ui->reader_toast, true);
    }
    if (ui->image_view_open)
        return;
    if (ui->prompt_kind == PROMPT_JUMP && ui->prompt) {
        epass_edit_result_t result = epass_editor_tick(&ui->editor, now);
        if (result == EPASS_EDIT_CHANGED)
            refresh_prompt(ui);
    }
    if (ui->details.visible) {
        epass_details_tick(&ui->details);
        return;
    }
    if (ui->popup.visible) {
        epass_popup_menu_tick(&ui->popup);
        return;
    }
    if (ui->confirm.visible || ui->prompt_kind != PROMPT_NONE)
        return;
    if (ui->view == VIEW_READER) {
        if (ui->nav_mode != NAV_HIDDEN) {
            nav_tick(ui, now);
        } else {
            if (ui->engine && ui->reader_enter_down)
                reader_enter_tick(ui, now);
            if (!ui->page_pending && ui->page_held != HAL_KEY_COUNT &&
                (int32_t)(now - ui->page_repeat_at) >= 0) {
                bool turned = false;
                if (ui->page_held == HAL_KEY_1 && ui->reader_current > 0) {
                    reader_request_page(ui, ui->reader_current - 1);
                    turned = true;
                } else if (ui->page_held == HAL_KEY_2 &&
                           ui->reader_current + 1 < ui->reader_pages) {
                    reader_request_page(ui, ui->reader_current + 1);
                    turned = true;
                }
                if (turned)
                    ui->page_repeat_at = now + EBOOK_PAGE_REPEAT_MS;
                else
                    ui->page_held = HAL_KEY_COUNT;
            }
        }
    } else if (ui->enter_down && !ui->enter_long_fired && list_has_long_action(ui) &&
               (int32_t)(now - ui->enter_down_at) >= (int32_t)EPASS_KEY_HOLD_MS) {
        ui->enter_down = false;
        ui->enter_long_fired = false;
        list_long_action(ui);
    }
}
