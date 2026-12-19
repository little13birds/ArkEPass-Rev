#define _POSIX_C_SOURCE 200809L
/* Sonix music-page layout adapted for the ePass four-key/LVGL App runtime.
 * UI layout and bitmap icons derive from Sonix Player (GPL-3.0).
 * Audio stays on the ePass TinyALSA/TAC5242 path. */
#include "sonix_app.h"
#include "epass_widgets.h"
#include "epass_storage.h"
#include <limits.h>
#include "library_db.h"

#include <lvgl/src/misc/cache/instance/lv_image_cache.h>

#include <poll.h>
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

const char *resolve_font_path(void)
{
    const char *env = getenv("SONIX_FONT_PATH");
    if (env && env[0] && access(env, R_OK) == 0)
        return env;
    static const char *const sd_fonts[] = {
        "/sd/.sonix_music/font.otf",
        "/sd/.sonix_music/font.ttf",
    };
    for (size_t i = 0; i < sizeof(sd_fonts) / sizeof(sd_fonts[0]); ++i) {
        if (access(sd_fonts[i], R_OK) == 0)
            return sd_fonts[i];
    }
    static char bundled[PATH_MAX];
    if (epass_app_resource(bundled, sizeof bundled, "font.otf") && access(bundled, R_OK) == 0)
        return bundled;
    return FONT_BODY_PATH;
}

sonix_app_t *current_app;
static volatile sig_atomic_t stopping;

uint32_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)((uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u);
}

static void stop_signal(int sig) { (void)sig; stopping = 1; }

void font(lv_obj_t *obj, const lv_font_t *value, uint32_t color)
{
    if (value)
        lv_obj_set_style_text_font(obj, value, 0);
    lv_obj_set_style_text_color(obj, lv_color_hex(color), 0);
}

lv_obj_t *label(lv_obj_t *parent, const lv_font_t *f, uint32_t color,
                int x, int y, int w, int h, const char *text)
{
    return epass_caption(parent,f,color,x,y,w,h,text);
}

lv_obj_t *box(lv_obj_t *parent, int x, int y, int w, int h,
              int radius, uint32_t bg)
{
    return epass_panel(parent,x,y,w,h,radius,bg);
}

lv_obj_t *icon(lv_obj_t *parent, const lv_image_dsc_t *src, int x, int y)
{
    lv_obj_t *obj = lv_image_create(parent);
    lv_image_set_src(obj, src);
    lv_obj_set_pos(obj, x, y);
    return obj;
}

void notify(const char *message)
{
    sonix_app_t *app = current_app;
    lv_label_set_text(app->toast, message);
    lv_obj_remove_flag(app->toast, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(app->toast);
    app->toast_until = now_ms() + 2200;
}

const char *mode_name(play_mode_t mode)
{
    static const char *const names[PLAY_MODE_COUNT] = {
        "顺序播放", "列表循环", "单曲循环", "随机播放", "随机循环",
    };
    return (unsigned)mode < PLAY_MODE_COUNT ? names[mode] : names[0];
}

static bool text_fits_one_line(lv_obj_t *obj, const char *text, int32_t width)
{
    lv_point_t size = {0};
    lv_text_get_size(&size, text, lv_obj_get_style_text_font(obj, LV_PART_MAIN),
                     lv_obj_get_style_text_letter_space(obj, LV_PART_MAIN),
                     lv_obj_get_style_text_line_space(obj, LV_PART_MAIN),
                     LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    return size.x <= width;
}

/* LVGL adds only three spaces between circular marquee repetitions. */
static void marquee_set_overflow(lv_obj_t *obj, const char *text)
{
    static const char gap[] = "        ";
    size_t len = strlen(text);
    char *spaced = malloc(len + sizeof(gap));
    if (!spaced) {
        lv_label_set_text(obj, text);
        return;
    }
    memcpy(spaced, text, len);
    memcpy(spaced + len, gap, sizeof(gap));
    lv_label_set_text(obj, spaced);
    free(spaced);
}

static void marquee_set_text(lv_obj_t *obj, const char *text)
{
    if (!text)
        text = "";
    if (text_fits_one_line(obj, text, lv_obj_get_width(obj)))
        lv_label_set_text(obj, text);
    else
        marquee_set_overflow(obj, text);
}

static void close_exit_menu(sonix_app_t *app);
static void open_search_cb(lv_event_t *event);

static void start_track_paths(sonix_app_t *app, char *const *paths, unsigned count,
                              unsigned index, unsigned seek_ms)
{
    if (!paths || index >= count)
        return;
    if (!music_audio_play_queue(&app->audio, paths, count, index, seek_ms)) {
        notify("无法启动音频输出");
        return;
    }
    if (app->page != PAGE_PLAYER) {
        nav_push_current(app, NULL);
        app->player_return = app->page;
    }
    app->quick_return_player = false;
    app->shown_track_seq = UINT_MAX;
    app->shown_state = -1;
    app->counted_current = false;
    show_page(app, PAGE_PLAYER);
}

void start_from_indices(sonix_app_t *app, const music_index_list_t *list,
                        size_t start_pos, unsigned seek_ms)
{
    if (!list || start_pos >= list->count)
        return;
    char **paths = calloc(list->count, sizeof(*paths));
    if (!paths)
        return;
    unsigned valid = 0;
    unsigned mapped_start = 0;
    for (size_t i = 0; i < list->count; ++i) {
        char buf[1024];
        if (music_library_copy_track(&app->library, list->indices[i], buf, sizeof(buf), NULL)) {
            if (i == start_pos)
                mapped_start = valid;
            paths[valid] = strdup(buf);
            if (!paths[valid])
                break;
            ++valid;
        }
    }
    if (valid && mapped_start < valid)
        start_track_paths(app, paths, valid, mapped_start, seek_ms);
    for (unsigned i = 0; i < valid; ++i)
        free(paths[i]);
    free(paths);
}

void present_list_at(sonix_app_t *app, list_mode_t mode, size_t target_pos)
{
    app->list_mode = mode;
    size_t count = list_total_count(app);
    size_t pos = count && target_pos < count ? target_pos
                                             : (count ? count - 1u : 0u);
    app->list_offset = count ? (pos / LIST_ROWS) * LIST_ROWS : 0u;
    update_list(app);
    show_page(app, PAGE_LIST);
    if (pos > 0u)
        move_list_to_index(app, pos);
}

void open_all_tracks(sonix_app_t *app)
{
    app->list_mode = LIST_ALL;
    rebuild_current_list(app);
    present_list_at(app, LIST_ALL, 0u);
}

void open_groups(sonix_app_t *app, music_group_kind_t kind, const char *title)
{
    app->group_kind = kind;
    snprintf(app->group_title, sizeof(app->group_title), "%s",
             title ? title : group_kind_title(kind));
    app->list_mode = LIST_GROUPS;
    rebuild_current_list(app);
    present_list_at(app, LIST_GROUPS, 0u);
}

void open_group_tracks(sonix_app_t *app, music_group_kind_t kind, const char *title)
{
    app->group_kind = kind;
    snprintf(app->group_title, sizeof(app->group_title), "%.127s", title ? title : "");
    app->list_mode = LIST_GROUP_TRACKS;
    rebuild_current_list(app);
    present_list_at(app, LIST_GROUP_TRACKS, 0u);
}

void rebuild_favs(sonix_app_t *app)
{
    music_index_list_close(&app->items);
    size_t cap = 0;
    for (size_t i = 0; i < app->state_cfg.fav_count; ++i) {
        ssize_t idx = music_library_find_path(&app->library, app->state_cfg.favs[i]);
        if (idx >= 0) {
            if (app->items.count == cap) {
                size_t next = cap ? cap * 2 : 32;
                size_t *arr = realloc(app->items.indices, next * sizeof(*arr));
                if (!arr)
                    break;
                app->items.indices = arr;
                cap = next;
            }
            app->items.indices[app->items.count++] = (size_t)idx;
        }
    }
    if (app->list_offset >= app->items.count)
        app->list_offset = app->items.count ?
                           ((app->items.count - 1) / LIST_ROWS) * LIST_ROWS : 0;
}

void open_favs(sonix_app_t *app)
{
    app->list_mode = LIST_FAVS;
    rebuild_favs(app);
    present_list_at(app, LIST_FAVS, 0u);
}

typedef struct {
    size_t idx;
    unsigned count;
} count_sort_t;

static int cmp_most_played(const void *a, const void *b)
{
    const count_sort_t *l = a;
    const count_sort_t *r = b;
    if (l->count != r->count)
        return r->count > l->count ? 1 : -1;
    return l->idx > r->idx ? 1 : -1;
}

void rebuild_most_played(sonix_app_t *app)
{
    music_index_list_close(&app->items);
    count_sort_t *tmp = calloc(app->state_cfg.count_len ? app->state_cfg.count_len : 1,
                               sizeof(*tmp));
    size_t n = 0;
    if (tmp) {
        for (size_t i = 0; i < app->state_cfg.count_len; ++i) {
            ssize_t idx = music_library_find_path(&app->library, app->state_cfg.counts[i].path);
            if (idx >= 0 && app->state_cfg.counts[i].count > 0)
                tmp[n++] = (count_sort_t){(size_t)idx, app->state_cfg.counts[i].count};
        }
        if (n > 1)
            qsort(tmp, n, sizeof(*tmp), cmp_most_played);
        if (n) {
            app->items.indices = malloc(n * sizeof(*app->items.indices));
            if (app->items.indices) {
                for (size_t i = 0; i < n; ++i)
                    app->items.indices[i] = tmp[i].idx;
                app->items.count = n;
            }
        }
        free(tmp);
    }
}

void open_most_played(sonix_app_t *app)
{
    app->list_mode = LIST_MOST_PLAYED;
    rebuild_most_played(app);
    present_list_at(app, LIST_MOST_PLAYED, 0u);
}

void rebuild_active_queue(sonix_app_t *app)
{
    music_index_list_close(&app->items);
    free(app->queue_slots);
    app->queue_slots = NULL;
    if (app->audio.queue_mu_ready) {
        pthread_mutex_lock(&app->audio.queue_mu);
        unsigned qn = app->audio.queue_count;
        if (qn && app->audio.play_order && app->audio.queue_paths) {
            size_t *arr = malloc(qn * sizeof(*arr));
            unsigned *slots = malloc(qn * sizeof(*slots));
            size_t cnt = 0;
            if (arr && slots) {
                for (unsigned i = 0; i < qn; ++i) {
                    unsigned qi = app->audio.play_order[i];
                    if (qi < qn && app->audio.queue_paths[qi]) {
                        ssize_t idx = music_library_find_path(&app->library,
                                                              app->audio.queue_paths[qi]);
                        if (idx >= 0) {
                            arr[cnt++] = (size_t)idx;
                            slots[cnt - 1] = i;
                        }
                    }
                }
                app->items.indices = arr;
                app->items.count = cnt;
                app->queue_slots = slots;
            } else {
                free(arr);
                free(slots);
            }
        }
        pthread_mutex_unlock(&app->audio.queue_mu);
    }
    app->shown_queue_ver = atomic_load(&app->audio.queue_version);
}

void open_active_queue(sonix_app_t *app)
{
    app->list_mode = LIST_QUEUE;
    rebuild_active_queue(app);
    size_t cur_pos = 0u;
    if (app->audio.active && app->queue_slots && app->audio.queue_mu_ready) {
        pthread_mutex_lock(&app->audio.queue_mu);
        unsigned order_pos = app->audio.order_pos;
        pthread_mutex_unlock(&app->audio.queue_mu);
        for (size_t i = 0; i < app->items.count; ++i) {
            if (app->queue_slots[i] == order_pos) {
                cur_pos = i;
                break;
            }
        }
    }
    present_list_at(app, LIST_QUEUE, cur_pos);
}

void open_settings(sonix_app_t *app)
{
    present_list_at(app, LIST_SETTINGS, app->settings_focus_idx);
}

void start_library_rescan(sonix_app_t *app, bool force, bool startup_initial)
{
    const char *root = app->library.root ? app->library.root : "/sd/music";
    for (int i = 0; i < 4; ++i)
        app->scan_log_lines[i][0] = '\0';
    app->shown_scan_seq = UINT_MAX;
    if (music_library_rescan_async(&app->library, root, force)) {
        app->shown_lib_ver = UINT_MAX;
        open_scan_modal(app, startup_initial);
        update_settings(app);
    } else {
        notify("无法启动曲库扫描");
    }
}

void rebuild_current_list(sonix_app_t *app)
{
    if (app->list_mode == LIST_ALL) {
        music_index_list_close(&app->items);
        music_filter_all(&app->library, &app->items);
    } else if (app->list_mode == LIST_GROUPS) {
        music_groups_close(&app->groups);
        music_groups_build(&app->library, app->group_kind, &app->groups);
    } else if (app->list_mode == LIST_GROUP_TRACKS) {
        music_index_list_close(&app->items);
        music_filter_group(&app->library, app->group_kind, app->group_title, &app->items);
    } else if (app->list_mode == LIST_FAVS) {
        rebuild_favs(app);
    } else if (app->list_mode == LIST_MOST_PLAYED) {
        rebuild_most_played(app);
    } else if (app->list_mode == LIST_QUEUE) {
        rebuild_active_queue(app);
    } else if (app->list_mode == LIST_SEARCH) {
        music_index_list_close(&app->items);
        music_filter_search_scope(&app->library, app->search_query,
                                  app->search_scope, &app->items);
    } else if (app->list_mode == LIST_BROWSER && app->browser_dir) {
        music_browser_t updated = {0};
        if (music_browser_open(&app->library, app->browser_dir, &updated)) {
            music_browser_close(&app->browser);
            app->browser = updated;
        }
    }
}

bool open_browser_at(sonix_app_t *app, char *directory, const char *select_name,
                     size_t offset, size_t focus_row)
{
    music_browser_t browser = {0};
    if (!directory || !music_browser_open(&app->library, directory, &browser)) {
        free(directory);
        return false;
    }
    music_browser_close(&app->browser);
    free(app->browser_dir);
    app->browser = browser;
    app->browser_dir = directory;
    snprintf(app->state_cfg.last_browser_dir, sizeof(app->state_cfg.last_browser_dir), "%s", directory);
    size_t target_pos = offset + focus_row;
    if (select_name && select_name[0]) {
        for (size_t i = 0; i < app->browser.count; ++i) {
            if (app->browser.entries[i].name &&
                strcmp(app->browser.entries[i].name, select_name) == 0) {
                target_pos = i;
                break;
            }
        }
    }
    present_list_at(app, LIST_BROWSER, target_pos);
    return true;
}

bool open_browser(sonix_app_t *app, char *directory)
{
    return open_browser_at(app, directory, NULL, 0u, 0u);
}

void open_categories(sonix_app_t *app)
{
    present_list_at(app, LIST_CATEGORIES, 0u);
}

static void home_tile_cb(lv_event_t *event)
{
    sonix_app_t *app = current_app;
    lv_obj_t *target = lv_event_get_target(event);
    for (unsigned i = 0; i < HOME_TILES; ++i) {
        if (target != app->home_tiles[i])
            continue;
        app->home_focus_index = i;
        nav_stack_clear(app);
        switch (i) {
        case 0: open_all_tracks(app); break;
        case 1: open_categories(app); break;
        case 2: open_favs(app); break;
        case 3: open_most_played(app); break;
        case 4: open_active_queue(app); break;
        case 5: {
            const char *root = app->library.root ? app->library.root : "/sd/music";
            const char *start = (app->state_cfg.last_browser_dir[0] &&
                                 access(app->state_cfg.last_browser_dir, F_OK) == 0)
                                ? app->state_cfg.last_browser_dir : root;
            if (!open_browser(app, strdup(start)) &&
                (start == root || !open_browser(app, strdup(root))))
                notify("无法打开音乐目录");
            break;
        }
        case 6: open_search_cb(event); break;
        case 7: open_settings(app); break;
        }
        return;
    }
}

static void popup_open(sonix_app_t *app, popup_menu_kind_t kind, size_t count, size_t focus_idx);
static void open_search_menu(sonix_app_t *app);

static const char *search_scope_label(music_search_scope_t scope)
{
    static const char *const scopes[] = {"全部", "歌曲", "艺人", "专辑", "流派"};
    unsigned idx = (unsigned)scope;
    return idx < MUSIC_SEARCH_SCOPES ? scopes[idx] : scopes[0];
}

void update_search_header(sonix_app_t *app)
{
    size_t len = strlen(app->search_query);
    if (len == 0) {
        lv_label_set_text(app->search_query_lbl, "输入拼音 / 首字母 / 关键词");
        lv_obj_set_style_text_color(app->search_query_lbl, lv_color_hex(0x7c8899), 0);
        lv_obj_set_style_image_recolor(app->search_input_icon, lv_color_hex(0x7c8ea6), 0);
        lv_obj_set_style_border_color(app->search_input_box, lv_color_hex(0x465870), 0);
    } else {
        lv_label_set_text_fmt(app->search_query_lbl, "%s%s|",
                              len > 24u ? "…" : "",
                              app->search_query + (len > 24u ? len - 24u : 0u));
        lv_obj_set_style_text_color(app->search_query_lbl, lv_color_hex(0xffffff), 0);
        lv_obj_set_style_image_recolor(app->search_input_icon, lv_color_hex(0x9bc8ff), 0);
        lv_obj_set_style_border_color(app->search_input_box, lv_color_hex(0x5e89bb), 0);
    }
    set_list_focus(app, app->list_focus_row);
}

static void apply_live_search(sonix_app_t *app)
{
    music_index_list_close(&app->items);
    music_filter_search_scope(&app->library, app->search_query,
                              app->search_scope, &app->items);
    app->list_mode = LIST_SEARCH;
    app->list_offset = 0;
    update_list(app);
    update_search_header(app);
}

static void open_search_cb(lv_event_t *event)
{
    (void)event;
    sonix_app_t *app = current_app;
    app->search_focus_idx = 0;
    show_page(app, PAGE_SEARCH);
    apply_live_search(app);
}

static void search_key_cb(lv_event_t *event)
{
    sonix_app_t *app = current_app;
    int ch = (int)(intptr_t)lv_event_get_user_data(event);
    size_t len = strlen(app->search_query);
    if (ch > 0 && len + 1 < sizeof(app->search_query)) {
        app->search_query[len] = (char)ch;
        app->search_query[len + 1] = '\0';
        apply_live_search(app);
    }
}

static void search_bksp_cb(lv_event_t *event)
{
    (void)event;
    sonix_app_t *app = current_app;
    size_t len = strlen(app->search_query);
    if (len > 0) {
        app->search_query[len - 1] = '\0';
        apply_live_search(app);
    }
}

static void search_clear_cb(lv_event_t *event)
{
    (void)event;
    sonix_app_t *app = current_app;
    if (app->search_query[0] != '\0') {
        app->search_query[0] = '\0';
        apply_live_search(app);
    }
}

static void search_scope_cb(lv_event_t *event)
{
    (void)event;
    /* The ellipsis opens the shared search actions menu. */
    open_search_menu(current_app);
}

static void search_close_cb(lv_event_t *event)
{
    (void)event;
    show_page(current_app, PAGE_LIST);
}

static void search_focus_color_cb(lv_event_t *event)
{
    lv_obj_t *key = lv_event_get_target(event);
    bool focused = lv_event_get_code(event) == LV_EVENT_FOCUSED;
    uint32_t fg = focused ? 0x14263b : 0xffffff;
    if (key == current_app->search_close_btn) {
        for (int i = 0; i < 2; ++i) {
            if (current_app->search_close_lines[i])
                lv_obj_set_style_line_color(current_app->search_close_lines[i],
                                            lv_color_hex(fg), 0);
        }
        return;
    }
    lv_obj_t *caption = lv_obj_get_child(key, 0);
    if (caption)
        lv_obj_set_style_text_color(caption, lv_color_hex(fg), 0);
}

static void reopen_search_keyboard(sonix_app_t *app)
{
    app->search_focus_idx = 0;
    show_page(app, PAGE_SEARCH);
    update_search_header(app);
}

static void update_search_menu_labels(sonix_app_t *app)
{
    if (!app->popup_labels[0])
        return;
    lv_label_set_text(app->popup_labels[0], "清空关键词");
    lv_label_set_text(app->popup_labels[1], "退格删字");
    lv_label_set_text_fmt(app->popup_labels[2], "范围: %s",
                          search_scope_label(app->search_scope));
    lv_label_set_text(app->popup_labels[3], "返回键盘");
    lv_label_set_text(app->popup_labels[4], "关闭键盘");
}

static void search_menu_action(sonix_app_t *app, size_t choice)
{
    if (choice == 0u) {
        if (app->search_query[0] != '\0') {
            app->search_query[0] = '\0';
            apply_live_search(app);
        }
    } else if (choice == 1u) {
        size_t len = strlen(app->search_query);
        if (len > 0) {
            app->search_query[len - 1] = '\0';
            apply_live_search(app);
        }
    } else if (choice == 2u) {
        app->search_scope = (music_search_scope_t)(((unsigned)app->search_scope + 1u) %
                                                   MUSIC_SEARCH_SCOPES);
        update_search_menu_labels(app);
        apply_live_search(app);
    } else if (choice == 3u) {
        popup_close(app, true);
    } else {
        popup_close(app, false);
        show_page(app, PAGE_LIST);
    }
}

static void open_search_menu(sonix_app_t *app)
{
    lv_label_set_text(app->popup_title, "搜索操作");
    update_search_menu_labels(app);
    popup_open(app, MENU_SEARCH, SEARCH_MENU_ITEMS, 0u);
}

void open_player_cb(lv_event_t *event)
{
    sonix_app_t *app = current_app;
    /* A new audio track may refresh and re-focus the mini player. Only an
     * actual Enter dispatch may navigate from a list into the player. */
    if (event && !app->user_enter_dispatch)
        return;
    char path[1024];
    if (app->audio.active && music_audio_current_path(&app->audio, path, sizeof(path))) {
        if (app->page != PAGE_PLAYER) {
            nav_push_current(app, NULL);
            app->player_return = app->page;
        }
        app->quick_return_player = false;
        show_page(app, PAGE_PLAYER);
        return;
    }
    if (app->state_cfg.last_track[0]) {
        ssize_t idx = music_library_find_path(&app->library, app->state_cfg.last_track);
        if (idx >= 0) {
            music_index_list_t all = {0};
            music_filter_all(&app->library, &all);
            size_t pos = 0;
            for (size_t i = 0; i < all.count; ++i) {
                if (all.indices[i] == (size_t)idx) {
                    pos = i;
                    break;
                }
            }
            app->resume_handled = true;
            start_from_indices(app, &all, pos, app->state_cfg.last_ms);
            music_index_list_close(&all);
            return;
        }
    }
    notify("当前无播放队列");
}

static void row_cb(lv_event_t *event)
{
    sonix_app_t *app = current_app;
    if (!app->user_enter_dispatch)
        return;
    lv_obj_t *target = lv_event_get_target(event);
    for (unsigned row = 0; row < LIST_ROWS; ++row) {
        if (target != app->list_rows[row])
            continue;
        size_t index = app->list_offset + row;
        app->list_focus_row = row;
        if (app->list_mode == LIST_SETTINGS) {
            setting_activate_item(app, index);
            return;
        }
        if (app->list_mode == LIST_GUIDE) {
            open_guide_topic(app, index);
            return;
        }
        if (app->list_mode == LIST_CATEGORIES) {
            if (index < CATEGORY_TILES) {
                nav_push_current(app, NULL);
                open_groups(app, (music_group_kind_t)index,
                            group_kind_title((music_group_kind_t)index));
            }
            return;
        }
        if (app->list_mode == LIST_GROUPS) {
            if (index >= app->groups.count)
                return;
            nav_push_current(app, app->groups.entries[index].name);
            open_group_tracks(app, app->group_kind, app->groups.entries[index].name);
            return;
        }
        if (app->list_mode == LIST_BROWSER) {
            if (index >= app->browser.count)
                return;
            const music_browser_entry_t *entry = &app->browser.entries[index];
            if (entry->is_dir) {
                size_t length = strlen(app->browser_dir) + strlen(entry->name) + 2;
                char *path = malloc(length);
                if (path) {
                    char child_name[256];
                    snprintf(child_name, sizeof(child_name), "%s", entry->name);
                    snprintf(path, length, "%s/%s", app->browser_dir, entry->name);
                    size_t prev_depth = app->nav_depth;
                    nav_push_current(app, child_name);
                    if (!open_browser(app, path)) {
                        app->nav_depth = prev_depth;
                        notify("无法打开目录");
                    }
                }
            } else {
                music_index_list_t folder_list = {0};
                size_t *arr = calloc(app->browser.count, sizeof(*arr));
                size_t cnt = 0;
                size_t start_pos = 0;
                if (arr) {
                    for (size_t i = 0; i < app->browser.count; ++i) {
                        if (!app->browser.entries[i].is_dir &&
                            app->browser.entries[i].track_index != SIZE_MAX) {
                            if (i == index)
                                start_pos = cnt;
                            arr[cnt++] = app->browser.entries[i].track_index;
                        }
                    }
                    folder_list.indices = arr;
                    folder_list.count = cnt;
                    start_from_indices(app, &folder_list, start_pos, 0);
                    music_index_list_close(&folder_list);
                }
            }
            return;
        }
        if (app->list_mode == LIST_QUEUE && index < app->items.count && app->queue_slots) {
            if (music_audio_play_order_pos(&app->audio, app->queue_slots[index])) {
                nav_push_current(app, NULL);
                app->quick_return_player = false;
                app->player_return = PAGE_LIST;
                show_page(app, PAGE_PLAYER);
            }
            return;
        }
        if (index < app->items.count)
            start_from_indices(app, &app->items, index, 0);
        return;
    }
}

void set_list_focus(sonix_app_t *app, size_t row)
{
    if (row >= LIST_ROWS)
        row = 0;
    size_t prev_row = app->list_focus_row;
    app->list_focus_row = row;
    if (app->list_mode == LIST_SETTINGS && app->list_offset + row < SETTINGS_ITEMS)
        app->settings_focus_idx = app->list_offset + row;
    for (size_t i = 0; i < LIST_ROWS; ++i) {
        bool active = (i == row) && !lv_obj_has_flag(app->list_rows[i], LV_OBJ_FLAG_HIDDEN);
        lv_label_set_long_mode(app->list_names[i],
                               active ? LV_LABEL_LONG_SCROLL_CIRCULAR : LV_LABEL_LONG_DOT);
        if (active)
            marquee_set_text(app->list_names[i], app->list_name_cache[i]);
        else if (i == prev_row && prev_row != row)
            lv_label_set_text(app->list_names[i], app->list_name_cache[i]);
    }
    const char *badge = app->list_mode == LIST_SEARCH
                            ? search_scope_label(app->search_scope) : "";
    uint32_t badge_col = app->list_mode == LIST_SEARCH ? 0x9bc8ff : 0xb8b8b8;
    bool has_row = !lv_obj_has_flag(app->list_rows[row], LV_OBJ_FLAG_HIDDEN);
    const char *info_title;
    if (app->list_idx_lbl) {
        bool show_idx = has_row && app->list_idx_cache[row][0] != '\0';
        bool has_page = !lv_obj_has_flag(app->list_scroll_thumb, LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text(app->list_idx_lbl, show_idx ? app->list_idx_cache[row] : "");
        lv_obj_set_x(app->list_idx_lbl, sx(app, has_page ? 204 : 280));
    }
    if (has_row) {
        info_title = app->list_sub_cache[row][0] ? app->list_sub_cache[row] : " ";
        lv_label_set_text(app->list_info_meta,
                          app->list_meta_cache[row][0] ? app->list_meta_cache[row] : " ");
        if (app->list_mode != LIST_SEARCH && app->list_badge_cache[row][0]) {
            badge = app->list_badge_cache[row];
            badge_col = app->list_badge_color[row] ? app->list_badge_color[row] : 0xb8b8b8;
        }
    } else {
        bool empty_live_search = (app->page == PAGE_SEARCH && app->list_mode == LIST_SEARCH);
        info_title = empty_live_search ? "" : "暂无内容";
        lv_label_set_text(app->list_info_meta, empty_live_search ? "" : " ");
    }
    if (badge[0]) {
        lv_label_set_text(app->list_scope_lbl, badge);
        lv_obj_set_style_text_color(app->list_scope_lbl, lv_color_hex(badge_col), 0);
        lv_obj_remove_flag(app->list_scope_lbl, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_width(app->list_info_title, sx(app, 234));
    } else {
        lv_obj_add_flag(app->list_scope_lbl, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_width(app->list_info_title, sx(app, 332));
    }
    marquee_set_text(app->list_info_title, info_title);
}

static void row_focus_cb(lv_event_t *event)
{
    sonix_app_t *app = current_app;
    lv_obj_t *target = lv_event_get_target(event);
    for (size_t i = 0; i < LIST_ROWS; ++i) {
        if (app->list_rows[i] == target) {
            set_list_focus(app, i);
            return;
        }
    }
}

/* ---- Unified Track / Player / Quick / Search Popup Menu Helpers ---- */

static void close_more_overlay(sonix_app_t *app)
{
    if (app->popup_kind != MENU_MORE)
        return;
    popup_close(app, false);
    show_page(app, PAGE_PLAYER);
}

static void anim_bg_opa_cb(void *var, int32_t v)
{
    lv_obj_set_style_bg_opa((lv_obj_t *)var, (lv_opa_t)v, 0);
}

static void anim_obj_opa_cb(void *var, int32_t v)
{
    lv_obj_set_style_opa((lv_obj_t *)var, (lv_opa_t)v, 0);
}

static void anim_hide_cb(lv_anim_t *a)
{
    lv_obj_add_flag((lv_obj_t *)a->var, LV_OBJ_FLAG_HIDDEN);
}

static void start_fade_anim(lv_obj_t *obj, lv_anim_exec_xcb_t exec_cb,
                            int32_t from, int32_t to, uint32_t dur_ms, bool hide_end)
{
    lv_anim_delete(obj, NULL);
    if (from == to) {
        exec_cb(obj, to);
        if (hide_end)
            lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, obj);
    lv_anim_set_exec_cb(&a, exec_cb);
    lv_anim_set_values(&a, from, to);
    lv_anim_set_duration(&a, dur_ms);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    if (hide_end)
        lv_anim_set_completed_cb(&a, anim_hide_cb);
    lv_anim_start(&a);
}

void reset_lyric_cache(sonix_app_t *app)
{
    for (unsigned i = 0; i < LYRIC_CACHE_LINES; ++i) {
        for (unsigned j = 0; j < 2; ++j) {
            if (app->lyric_cache[i].masks[j])
                lv_draw_buf_destroy(app->lyric_cache[i].masks[j]);
            app->lyric_cache[i].masks[j] = NULL;
        }
        app->lyric_cache[i].index = -1;
    }
    app->shown_lyric_line = -2;
}

/* Called after the display has released its image and canvas objects. */
void free_lyric_render_buffers(sonix_app_t *app)
{
    reset_lyric_cache(app);
    if (app->lyrics_bitmap)
        lv_draw_buf_destroy(app->lyrics_bitmap);
    if (app->lyrics_scratch)
        lv_draw_buf_destroy(app->lyrics_scratch);
}

static lv_draw_buf_t *lyric_mask(sonix_app_t *app, int index, bool center)
{
    unsigned slot = (unsigned)index % LYRIC_CACHE_LINES;
    if (app->lyric_cache[slot].index != index) {
        for (unsigned i = 0; i < 2; ++i) {
            if (app->lyric_cache[slot].masks[i])
                lv_draw_buf_destroy(app->lyric_cache[slot].masks[i]);
            app->lyric_cache[slot].masks[i] = NULL;
        }
        app->lyric_cache[slot].index = index;
    }
    if (app->lyric_cache[slot].masks[center])
        return app->lyric_cache[slot].masks[center];

    int width = sx(app, 324);
    int max_height = sy(app, 360);
    lv_obj_t *style = app->lyrics_labels[center ? LYRICS_VIEW_LINES / 2 : 0];
    lv_draw_label_dsc_t text;
    lv_draw_label_dsc_init(&text);
    text.text = app->lyrics.lines[index].text;
    text.font = lv_obj_get_style_text_font(style, LV_PART_MAIN);
    text.letter_space = lv_obj_get_style_text_letter_space(style, LV_PART_MAIN);
    text.line_space = lv_obj_get_style_text_line_space(style, LV_PART_MAIN);
    text.align = LV_TEXT_ALIGN_CENTER;
    lv_text_get_size(&text.text_size, text.text, text.font, text.letter_space,
                     text.line_space, width, LV_TEXT_FLAG_NONE);
    int height = text.text_size.y;
    if (height <= 0 || height > max_height)
        return NULL;
    if (!app->lyrics_scratch) {
        app->lyrics_scratch = lv_draw_buf_create(width, max_height, LV_COLOR_FORMAT_A8, 0);
        if (!app->lyrics_scratch)
            return NULL;
        lv_canvas_set_draw_buf(app->lyrics_canvas, app->lyrics_scratch);
    }
    lv_draw_buf_t *mask = lv_draw_buf_create(width, height, LV_COLOR_FORMAT_A8, 0);
    if (!mask)
        return NULL;

    lv_area_t area = {0, 0, width - 1, height - 1};
    lv_draw_buf_clear(app->lyrics_scratch, &area);
    lv_layer_t layer;
    lv_canvas_init_layer(app->lyrics_canvas, &layer);
    lv_draw_label(&layer, &text, &area);
    lv_canvas_finish_layer(app->lyrics_canvas, &layer);

    lv_area_t bounds = {width, height, -1, -1};
    for (int y = 0; y < height; ++y) {
        const uint8_t *src = lv_draw_buf_goto_xy(app->lyrics_scratch, 0, y);
        memcpy(lv_draw_buf_goto_xy(mask, 0, y), src, (size_t)width);
        for (int x = 0; x < width; ++x) {
            if (src[x]) {
                if (x < bounds.x1) bounds.x1 = x;
                if (x > bounds.x2) bounds.x2 = x;
                if (y < bounds.y1) bounds.y1 = y;
                bounds.y2 = y;
            }
        }
    }
    app->lyric_cache[slot].bounds[center] = bounds;
    app->lyric_cache[slot].masks[center] = mask;
    return mask;
}

static int lyric_index(int focus, int row)
{
    int offset = row - LYRICS_VIEW_LINES / 2;
    return focus < 0 ? (offset < 0 ? -1 : offset) : focus + offset;
}

static bool render_lyric_window(sonix_app_t *app, int focus)
{
    const int mid = LYRICS_VIEW_LINES / 2;
    const int width = sx(app, 324);
    const int max_height = sy(app, 360);
    const int gap = sy(app, 10);
    int height = 0;
    int row_y[LYRICS_VIEW_LINES];
    lv_draw_buf_t *masks[LYRICS_VIEW_LINES] = {0};
    lv_area_t rows[LYRICS_VIEW_LINES];
    lv_area_t bounds = {width, max_height, -1, -1};

    for (int row = 0; row < LYRICS_VIEW_LINES; ++row) {
        row_y[row] = height;
        bool center = row == mid;
        int index = lyric_index(focus, row);
        if (index < 0 || index >= app->lyrics.count || !app->lyrics.lines[index].text[0]) {
            lv_obj_t *style = app->lyrics_labels[row];
            height += lv_obj_get_style_text_font(style, LV_PART_MAIN)->line_height + gap;
            continue;
        }
        masks[row] = lyric_mask(app, index, center);
        if (!masks[row])
            return false;
        rows[row] = app->lyric_cache[(unsigned)index % LYRIC_CACHE_LINES].bounds[center];
        if (rows[row].x2 >= rows[row].x1) {
            if (rows[row].x1 < bounds.x1) bounds.x1 = rows[row].x1;
            if (rows[row].x2 > bounds.x2) bounds.x2 = rows[row].x2;
            if (height + rows[row].y1 < bounds.y1) bounds.y1 = height + rows[row].y1;
            if (height + rows[row].y2 > bounds.y2) bounds.y2 = height + rows[row].y2;
        }
        height += (int)masks[row]->header.h + gap;
    }
    height -= gap;
    if (height > max_height - 2 * sy(app, 16) || bounds.x2 < bounds.x1)
        return false;

    if (!app->lyrics_bitmap) {
        app->lyrics_bitmap = lv_draw_buf_create(width, max_height, LV_COLOR_FORMAT_AL88, 0);
        if (!app->lyrics_bitmap)
            return false;
    }
    lv_obj_invalidate(app->lyrics_image);
    lv_image_cache_drop(app->lyrics_bitmap);
    if (!lv_draw_buf_reshape(app->lyrics_bitmap, LV_COLOR_FORMAT_AL88,
                             lv_area_get_width(&bounds), lv_area_get_height(&bounds), 0))
        return false;
    lv_draw_buf_clear(app->lyrics_bitmap, NULL);
    for (int row = 0; row < LYRICS_VIEW_LINES; ++row) {
        if (!masks[row] || rows[row].x2 < rows[row].x1)
            continue;
        int distance = abs(row - mid);
        uint8_t gray = distance == 0 ? 0xff : (distance == 1 ? 0xd0 : 0x90);
        lv_area_t area = rows[row];
        for (int y = area.y1; y <= area.y2; ++y) {
            const uint8_t *src = lv_draw_buf_goto_xy(masks[row], area.x1, y);
            lv_color16a_t *dst = lv_draw_buf_goto_xy(app->lyrics_bitmap, area.x1 - bounds.x1,
                                                    row_y[row] + y - bounds.y1);
            for (int x = area.x1; x <= area.x2; ++x)
                *dst++ = (lv_color16a_t){.lumi = gray, .alpha = *src++};
        }
    }
    lv_draw_buf_flush_cache(app->lyrics_bitmap, NULL);
    lv_image_set_src(app->lyrics_image, app->lyrics_bitmap);
    lv_obj_set_pos(app->lyrics_image, bounds.x1,
                   (max_height - 2 * sy(app, 16) - height) / 2 + bounds.y1);
    return true;
}

void refresh_lyrics_view(sonix_app_t *app, unsigned elapsed_ms, unsigned duration)
{
    if (!app->lyrics_visible || !app->lyrics_box || app->page != PAGE_PLAYER)
        return;
    if (app->lyrics.count == 0) {
        if (app->shown_lyric_line == -1)
            return;
        lv_obj_add_flag(app->lyrics_image, LV_OBJ_FLAG_HIDDEN);
        for (int i = 0; i < LYRICS_VIEW_LINES; ++i) {
            lv_label_set_text(app->lyrics_labels[i], i == LYRICS_VIEW_LINES / 2 ? "暂无歌词" : "");
            lv_obj_remove_flag(app->lyrics_labels[i], LV_OBJ_FLAG_HIDDEN);
        }
        app->shown_lyric_line = -1;
        return;
    }
    int focus = 0;
    if (app->lyrics.synced) {
        focus = lyrics_line_at(&app->lyrics, (int32_t)elapsed_ms);
    } else if (duration > 0 && app->lyrics.count > LYRICS_VIEW_LINES) {
        uint64_t dur_ms = (uint64_t)duration * 1000u;
        uint64_t span = (uint64_t)(app->lyrics.count - LYRICS_VIEW_LINES);
        focus = (int)((uint64_t)elapsed_ms * span / dur_ms) + LYRICS_VIEW_LINES / 2;
        if (focus >= app->lyrics.count)
            focus = app->lyrics.count - 1;
    } else {
        focus = LYRICS_VIEW_LINES / 2;
    }
    if (focus == app->shown_lyric_line) {
        if (app->page == PAGE_PLAYER && !app->vis_frame_rendered &&
            !lv_obj_has_flag(app->lyrics_image, LV_OBJ_FLAG_HIDDEN) &&
            app->lyrics_prefetch_step < 2) {
            bool center = app->lyrics_prefetch_step++ == 0;
            int next = (focus < 0 ? 0 : focus) + (center ? 1 : LYRICS_VIEW_LINES / 2 + 1);
            if (next < app->lyrics.count && app->lyrics.lines[next].text[0])
                lyric_mask(app, next, center);
        }
        return;
    }
    app->shown_lyric_line = focus;
    app->lyrics_prefetch_step = 0;
    bool cached = render_lyric_window(app, focus);
    lv_obj_set_flag(app->lyrics_image, LV_OBJ_FLAG_HIDDEN, !cached);
    for (int i = 0; i < LYRICS_VIEW_LINES; ++i) {
        if (!cached) {
            int idx = lyric_index(focus, i);
            lv_label_set_text(app->lyrics_labels[i],
                              idx >= 0 && idx < app->lyrics.count ? app->lyrics.lines[idx].text : "");
        }
        lv_obj_set_flag(app->lyrics_labels[i], LV_OBJ_FLAG_HIDDEN, cached);
    }
}

static void sync_player_layers(sonix_app_t *app);

void set_lyrics_overlay(sonix_app_t *app, bool show, bool animate)
{
    app->lyrics_visible = show;
    if (!app->lyrics_box || !app->lyrics_scrim)
        return;

    if (app->player_cover_blur_img) {
        lv_anim_delete(app->player_cover_blur_img, NULL);
        lv_obj_add_flag(app->player_cover_blur_img, LV_OBJ_FLAG_HIDDEN);
    }
    sync_player_layers(app);

    if (show) {
        lv_anim_delete(app->lyrics_scrim, NULL);
        lv_obj_add_flag(app->lyrics_scrim, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(app->lyrics_box, LV_OBJ_FLAG_HIDDEN);
        app->shown_lyric_line = -2;
        refresh_lyrics_view(app, atomic_load(&app->audio.elapsed_ms),
                            atomic_load(&app->audio.duration));
        if (animate) {
            start_fade_anim(app->lyrics_box, anim_obj_opa_cb, 0, LV_OPA_COVER, 240, false);
        } else {
            lv_anim_delete(app->lyrics_box, NULL);
            lv_obj_set_style_opa(app->lyrics_box, LV_OPA_COVER, 0);
        }
    } else if (animate) {
        if (!lv_obj_has_flag(app->lyrics_scrim, LV_OBJ_FLAG_HIDDEN)) {
            int cur = (int)lv_obj_get_style_bg_opa(app->lyrics_scrim, 0);
            start_fade_anim(app->lyrics_scrim, anim_bg_opa_cb, cur, 0, 180, true);
        }
        if (!lv_obj_has_flag(app->lyrics_box, LV_OBJ_FLAG_HIDDEN)) {
            int cur = (int)lv_obj_get_style_opa(app->lyrics_box, 0);
            start_fade_anim(app->lyrics_box, anim_obj_opa_cb, cur, 0, 160, true);
        }
    } else {
        lv_anim_delete(app->lyrics_scrim, NULL);
        lv_anim_delete(app->lyrics_box, NULL);
        lv_obj_add_flag(app->lyrics_scrim, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(app->lyrics_box, LV_OBJ_FLAG_HIDDEN);
    }
}

static void exit_seek_editing(sonix_app_t *app, bool commit)
{
    if (!app->seek_editing)
        return;
    bool sought = commit && app->seek_dirty;
    if (sought)
        music_audio_seek(&app->audio, app->seek_preview_ms);
    epass_adjust_cancel(&app->seek_adjust);
    app->seek_dirty = false;
    app->seek_editing = false;
    lv_obj_set_style_bg_color(app->player_progress, lv_color_hex(0x3584e4), LV_PART_INDICATOR);
    lv_obj_set_style_outline_color(app->player_progress, lv_color_hex(0x62a0ea), LV_STATE_FOCUSED);
    app->shown_state = -1;
    app->shown_elapsed = UINT_MAX;
    app->shown_elapsed_ms = UINT_MAX;
    if (sought) {
        app->state_cfg.last_ms = app->seek_preview_ms;
        state_commit(app, SONIX_PERSIST_CFG);
    }
}

static unsigned seek_step_ms(unsigned dur_sec, uint32_t held_ms)
{
    static const epass_ramp_tier_t short_tiers[] = {
        { 0u, 2000u }, { 1200u, 5000u }, { 2600u, 10000u }
    };
    static const epass_ramp_tier_t med_tiers[] = {
        { 0u, 5000u }, { 1200u, 10000u }, { 2600u, 20000u }
    };
    static const epass_ramp_tier_t long_tiers[] = {
        { 0u, 10000u }, { 1200u, 20000u }, { 2600u, 45000u }
    };
    const epass_ramp_tier_t *tiers = dur_sec < 120u ? short_tiers
                                   : dur_sec <= 600u ? med_tiers : long_tiers;
    return epass_ramp_step(tiers, 3u, held_ms);
}

static void apply_seek_step(sonix_app_t *app, int dir, uint32_t held_ms)
{
    unsigned dur_sec = atomic_load(&app->audio.duration);
    uint64_t dur_ms = (uint64_t)dur_sec * 1000u;
    unsigned step = seek_step_ms(dur_sec, held_ms);
    int64_t next = (int64_t)app->seek_preview_ms + (int64_t)dir * (int64_t)step;
    if (next < 0)
        next = 0;
    if ((uint64_t)next > dur_ms)
        next = (int64_t)dur_ms;
    app->seek_preview_ms = (unsigned)next;
    app->seek_dirty = true;
    char text[16];
    mmss(app->seek_preview_ms / 1000u, text);
    lv_label_set_text(app->player_time, text);
    unsigned val = dur_ms ? (unsigned)((uint64_t)app->seek_preview_ms * 1000u / dur_ms) : 0;
    lv_bar_set_value(app->player_progress, (int32_t)val, LV_ANIM_OFF);
    lv_label_set_text_fmt(app->player_status, "%s %c%us",
                          dir > 0 ? "快进" : "快退", dir > 0 ? '+' : '-', step / 1000u);
    refresh_lyrics_view(app, app->seek_preview_ms, dur_sec);
}

static void progress_cb(lv_event_t *event)
{
    (void)event;
    sonix_app_t *app = current_app;
    if (app->seek_editing) {
        exit_seek_editing(app, true);
        return;
    }
    if (!app->audio.active || atomic_load(&app->audio.duration) == 0) {
        notify("当前音轨不支持跳转");
        return;
    }
    app->seek_editing = true;
    epass_adjust_cancel(&app->seek_adjust);
    app->seek_dirty = false;
    app->seek_preview_ms = atomic_load(&app->audio.elapsed_ms);
    lv_obj_set_style_bg_color(app->player_progress, lv_color_hex(0xf5c211), LV_PART_INDICATOR);
    lv_obj_set_style_outline_color(app->player_progress, lv_color_hex(0xf5c211), LV_STATE_FOCUSED);
    lv_label_set_text(app->player_status, "进度调整");
}

static void sync_player_layers(sonix_app_t *app)
{
    if (!app->player_cover_vis_img || !app->player_cover_area)
        return;

    /* Never double-blur: Layer 1 stays crisp; dim it once when visualizer or lyrics sit on top */
    if (app->player_cover_blur_img) {
        lv_anim_delete(app->player_cover_blur_img, NULL);
        lv_obj_add_flag(app->player_cover_blur_img, LV_OBJ_FLAG_HIDDEN);
    }
    lv_obj_set_style_bg_color(app->player_cover_area, lv_color_hex(0x000000), 0);

    if (app->vis_mode == VIS_MODE_OFF) {
        if (app->cover_visible) {
            if (app->cover.valid) {
                lv_opa_t opa = app->lyrics_visible ? 128 : LV_OPA_COVER;
                lv_obj_set_style_image_opa(app->player_cover_img, opa, 0);
                lv_obj_remove_flag(app->player_cover_img, LV_OBJ_FLAG_HIDDEN);
                lv_obj_add_flag(app->player_cover_icon, LV_OBJ_FLAG_HIDDEN);
            } else {
                lv_obj_add_flag(app->player_cover_img, LV_OBJ_FLAG_HIDDEN);
                lv_obj_remove_flag(app->player_cover_icon, LV_OBJ_FLAG_HIDDEN);
            }
        } else {
            lv_obj_add_flag(app->player_cover_img, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(app->player_cover_icon, LV_OBJ_FLAG_HIDDEN);
        }
    } else {
        /* Visualizer renders opaque RGB565 with pre-dimmed cover baked into vis->bg_pixels,
         * avoiding a double full-screen LVGL software alpha-blend pass every frame. */
        lv_obj_add_flag(app->player_cover_img, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(app->player_cover_icon, LV_OBJ_FLAG_HIDDEN);
        if (app->vis.pixels) {
            sonix_vis_set_bg(&app->vis,
                             app->cover.valid ? (const uint16_t *)app->cover.dsc.data : NULL,
                             app->cover_visible);
        }
    }

    if (app->lyrics_scrim) {
        lv_anim_delete(app->lyrics_scrim, NULL);
        lv_obj_add_flag(app->lyrics_scrim, LV_OBJ_FLAG_HIDDEN);
    }
    if (app->vis_mode == VIS_MODE_OFF) {
        lv_obj_add_flag(app->player_cover_vis_img, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_remove_flag(app->player_cover_vis_img, LV_OBJ_FLAG_HIDDEN);
        if (app->lyrics_box)
            lv_obj_move_foreground(app->lyrics_box);
    }
}

static int current_vis_sync_ms(sonix_app_t *app)
{
    if (app->state_cfg.vis_delay_ms >= 0)
        return app->state_cfg.vis_delay_ms;
    return (int)atomic_load_explicit(&app->audio.vis_auto_delay_ms, memory_order_relaxed);
}

static void update_vis_hud(sonix_app_t *app, unsigned fps, bool has_fps)
{
    sonix_vis_set_hud(&app->vis, fps, has_fps, current_vis_sync_ms(app));
}

void apply_vis_mode(sonix_app_t *app, sonix_vis_mode_t mode)
{
    app->vis_mode = mode;
    if (!app->player_cover_vis_img || !app->player_cover_area)
        return;
    if (mode != VIS_MODE_OFF) {
        int px = sx(app, 360);
        if (sonix_vis_init(&app->vis, px)) {
            sonix_vis_reset(&app->vis);
            sonix_vis_set_bg(&app->vis,
                             app->cover.valid ? (const uint16_t *)app->cover.dsc.data : NULL,
                             app->cover_visible);
            int16_t lr[MUSIC_VIS_FRAMES * MUSIC_CHANNELS];
            unsigned frames = 0, rate = 0;
            if (atomic_load(&app->audio.state) == MUSIC_PLAYING)
                music_audio_vis_copy(&app->audio, lr, MUSIC_VIS_FRAMES, &frames, &rate);
            app->vis_fps_frames = 0;
            app->vis_fps_win_ms = now_ms();
            update_vis_hud(app, 0, false);
            sonix_vis_render(&app->vis, mode, lr, frames, rate);
            lv_image_set_src(app->player_cover_vis_img, &app->vis.dsc);
            app->last_vis_ms = now_ms();
        }
    }
    sync_player_layers(app);
}

void update_more_overlay(sonix_app_t *app)
{
    lv_label_set_text(app->popup_title, app->more_quick ? "快捷跳转" : "更多操作");
    if (app->more_quick) {
        static const char *const quick_names[6] = {
            "播放队列", "当前专辑", "当前艺人", "收藏歌曲", "全部歌曲", "返回播放页"
        };
        for (int i = 0; i < 6; ++i)
            lv_label_set_text(app->popup_labels[i], quick_names[i]);
        return;
    }
    char path[1024];
    bool has_path = music_audio_current_path(&app->audio, path, sizeof(path));
    bool is_fav = has_path && sonix_state_is_fav(&app->state_cfg, path);

    lv_label_set_text(app->popup_labels[0], app->cover_visible ? "封面: 开" : "封面: 关");
    lv_label_set_text_fmt(app->popup_labels[1], "画面: %s", sonix_vis_mode_name(app->vis_mode));
    lv_label_set_text(app->popup_labels[2], app->lyrics_visible ? "歌词: 开" : "歌词: 关");
    lv_label_set_text(app->popup_labels[3], "查看队列");
    lv_label_set_text(app->popup_labels[4], is_fav ? "取消收藏" : "添加到收藏");
    lv_label_set_text(app->popup_labels[5], "查看专辑");
    lv_label_set_text(app->popup_labels[6], "歌曲详情");
    lv_label_set_text(app->popup_labels[7], "播放工具");
}

bool open_current_group(sonix_app_t *app, music_group_kind_t kind)
{
    char path[1024];
    if (!music_audio_current_path(&app->audio, path, sizeof(path))) {
        notify("当前没有播放歌曲");
        return false;
    }
    sonix_tags_t tags = {0};
    ssize_t idx = music_library_find_path(&app->library, path);
    if (idx >= 0)
        music_library_copy_track(&app->library, (size_t)idx, NULL, 0, &tags);
    if (!tags.has_tags)
        sonix_tags_read(path, &tags);
    const char *name = kind == MUSIC_GROUP_ALBUM ? tags.album : tags.artist;
    if (!name[0]) {
        notify(kind == MUSIC_GROUP_ALBUM ? "没有专辑信息" : "没有艺人信息");
        return false;
    }
    music_index_list_t matches = {0};
    if (!music_filter_group(&app->library, kind, name, &matches) || !matches.count) {
        music_index_list_close(&matches);
        notify("曲库中没有对应歌曲");
        return false;
    }
    music_index_list_close(&app->items);
    app->items = matches;
    app->group_kind = kind;
    snprintf(app->group_title, sizeof(app->group_title), "%s", name);
    present_list_at(app, LIST_GROUP_TRACKS, 0u);
    return true;
}

static void open_player_menu(sonix_app_t *app, bool quick)
{
    if (app->popup_kind == MENU_MORE) {
        close_more_overlay(app);
        return;
    }
    if (app->seek_editing)
        exit_seek_editing(app, true);
    app->more_quick = quick;
    update_more_overlay(app);
    popup_open(app, MENU_MORE, quick ? 6u : (size_t)MORE_ITEMS, 0u);
}

static void open_more_cb(lv_event_t *event)
{
    (void)event;
    open_player_menu(current_app, false);
}

void open_play_tools(sonix_app_t *app)
{
    unsigned a = atomic_load(&app->audio.ab_start_plus_one);
    unsigned b = atomic_load(&app->audio.ab_end_ms);
    lv_label_set_text(app->popup_title, "播放工具");
    if (b && a) {
        lv_label_set_text_fmt(app->popup_labels[0], "关闭循环  %02u:%02u - %02u:%02u",
                              (a-1)/60000, (a-1)/1000%60, b/60000, b/1000%60);
    } else if (a) {
        lv_label_set_text_fmt(app->popup_labels[0], "标记终点 B    A %02u:%02u",
                              (a-1)/60000, (a-1)/1000%60);
    } else {
        lv_label_set_text(app->popup_labels[0], "AB 循环 · 标记起点 A");
    }
    lv_label_set_text(app->popup_labels[1], "清除标记");
    lv_label_set_text(app->popup_labels[2], "定位当前歌曲");
    lv_label_set_text(app->popup_labels[3], "系统信息");
    popup_open(app, MENU_PLAY_TOOLS, 4, 0);
}

static void play_tools_action(sonix_app_t *app, size_t idx)
{
    popup_close(app, false);
    if (idx == 3) {
        open_sysinfo_page(app);
        return;
    }
    show_page(app, PAGE_PLAYER);
    if (idx == 2) {
        char path[1024];
        if (!music_audio_current_path(&app->audio, path, sizeof(path)) ||
            music_library_find_path(&app->library, path) < 0) {
            notify("曲库中没有当前歌曲");
            return;
        }
        char *slash = strrchr(path, '/');
        if (!slash || slash == path || !slash[1]) {
            notify("无法定位所在目录");
            return;
        }
        *slash = 0;
        if (open_browser_at(app, strdup(path), slash + 1, 0, 0)) {
            nav_stack_clear(app);
            app->quick_return_player = true;
        } else {
            notify("无法打开所在目录");
        }
        return;
    }
    if (idx == 1) {
        music_audio_clear_ab(&app->audio);
        notify("已清除 AB 标记");
        return;
    }
    switch (music_audio_mark_ab(&app->audio)) {
    case AB_MARKED: notify("已标记 A，再次选择以标记 B"); break;
    case AB_LOOPING: notify("已开始 AB 循环"); break;
    case AB_CANCELLED: notify("已关闭 AB 循环"); break;
    case AB_SHORT: notify("B 应比 A 至少晚 1 秒"); break;
    default: notify("请先播放一首歌"); break;
    }
}

static void more_item_action(sonix_app_t *app, size_t idx)
{
    if (app->more_quick) {
        if (idx == 0u) {
            nav_stack_clear(app);
            app->quick_return_player = true;
            open_active_queue(app);
        } else if (idx == 1u || idx == 2u) {
            music_group_kind_t kind = idx == 1u ? MUSIC_GROUP_ALBUM : MUSIC_GROUP_ARTIST;
            if (open_current_group(app, kind)) {
                nav_stack_clear(app);
                app->quick_return_player = true;
            }
        } else if (idx == 3u) {
            nav_stack_clear(app);
            app->quick_return_player = true;
            open_favs(app);
        } else if (idx == 4u) {
            nav_stack_clear(app);
            app->quick_return_player = true;
            open_all_tracks(app);
        } else {
            close_more_overlay(app);
        }
        return;
    }
    if (idx == 0u) {
        app->cover_visible = !app->cover_visible;
        app->state_cfg.cover_visible = app->cover_visible;
        state_commit(app, SONIX_PERSIST_CFG);
        sync_player_layers(app);
        if (app->vis_mode != VIS_MODE_OFF && app->vis.pixels) {
            int16_t lr[MUSIC_VIS_FRAMES * MUSIC_CHANNELS];
            unsigned frames = 0, rate = 0;
            if (atomic_load(&app->audio.state) == MUSIC_PLAYING)
                music_audio_vis_copy(&app->audio, lr, MUSIC_VIS_FRAMES, &frames, &rate);
            update_vis_hud(app, app->vis.hud_fps, app->vis.hud_has_fps);
            sonix_vis_render(&app->vis, app->vis_mode, lr, frames, rate);
            lv_image_set_src(app->player_cover_vis_img, &app->vis.dsc);
        }
        update_more_overlay(app);
    } else if (idx == 1u) {
        sonix_vis_mode_t next = (sonix_vis_mode_t)(((unsigned)app->vis_mode + 1u) % VIS_MODE_COUNT);
        app->state_cfg.vis_mode = next;
        state_commit(app, SONIX_PERSIST_CFG);
        apply_vis_mode(app, next);
        update_more_overlay(app);
    } else if (idx == 2u) {
        bool next_show = !app->lyrics_visible;
        app->state_cfg.lyrics_visible = next_show;
        state_commit(app, SONIX_PERSIST_CFG);
        set_lyrics_overlay(app, next_show, true);
        if (next_show && app->lyrics.count == 0)
            notify("未找到歌词文件");
        update_more_overlay(app);
    } else if (idx == 3u) {
        popup_close(app, false);
        nav_push_current(app, NULL);
        open_active_queue(app);
    } else if (idx == 4u) {
        char path[1024];
        if (music_audio_current_path(&app->audio, path, sizeof(path))) {
            bool added = sonix_state_toggle_fav(&app->state_cfg, path);
            state_commit(app, SONIX_PERSIST_FAVS);
            notify(added ? "已添加到收藏" : "已取消收藏");
            if (app->player_return == PAGE_LIST && app->list_mode == LIST_FAVS) {
                rebuild_favs(app);
                update_list(app);
            }
        }
        close_more_overlay(app);
    } else if (idx == 5u) {
        size_t prev_depth = app->nav_depth;
        nav_push_current(app, NULL);
        if (!open_current_group(app, MUSIC_GROUP_ALBUM))
            app->nav_depth = prev_depth;
    } else if (idx == 6u) {
        popup_close(app, false);
        open_details_page(app);
    } else if (idx == 7u) {
        open_play_tools(app);
    }
}

static bool selected_list_path(sonix_app_t *app, char path[1024])
{
    lv_obj_t *focused = app->nav.group ? lv_group_get_focused(app->nav.group) : NULL;
    for (size_t row = 0; row < LIST_ROWS; ++row) {
        if (focused != app->list_rows[row])
            continue;
        size_t pos = app->list_offset + row;
        size_t track_index;
        if (app->list_mode == LIST_BROWSER) {
            if (pos >= app->browser.count || app->browser.entries[pos].is_dir)
                return false;
            track_index = app->browser.entries[pos].track_index;
        } else {
            if (app->list_mode == LIST_CATEGORIES ||
                app->list_mode == LIST_GROUPS || pos >= app->items.count)
                return false;
            track_index = app->items.indices[pos];
        }
        return track_index != SIZE_MAX &&
               music_library_copy_track(&app->library, track_index, path, 1024, NULL);
    }
    return false;
}

static void restore_context_focus(sonix_app_t *app)
{
    if (app->page != PAGE_LIST || !app->nav.group)
        return;
    size_t row = app->context_focus_row;
    while (row > 0 && lv_obj_has_flag(app->list_rows[row], LV_OBJ_FLAG_HIDDEN))
        --row;
    if (!lv_obj_has_flag(app->list_rows[row], LV_OBJ_FLAG_HIDDEN)) {
        lv_group_focus_obj(app->list_rows[row]);
        set_list_focus(app, row);
    }
}

static bool is_context_node_row(const sonix_app_t *app, size_t pos)
{
    if (app->list_mode == LIST_BROWSER)
        return pos < app->browser.count && app->browser.entries[pos].is_dir &&
               app->browser.entries[pos].name &&
               strcmp(app->browser.entries[pos].name, "..") != 0;
    if (app->list_mode == LIST_GROUPS)
        return pos < app->groups.count;
    if (app->list_mode == LIST_CATEGORIES)
        return pos == 0;
    return false;
}

static bool collect_context_node_tracks(sonix_app_t *app, size_t pos, music_index_list_t *out)
{
    memset(out, 0, sizeof(*out));
    if (app->list_mode == LIST_BROWSER) {
        if (pos >= app->browser.count || !app->browser.entries[pos].is_dir || !app->browser_dir)
            return false;
        char dir[1024];
        size_t dlen = strlen(app->browser_dir);
        if (dlen > 0 && app->browser_dir[dlen - 1] == '/')
            snprintf(dir, sizeof(dir), "%s%s", app->browser_dir, app->browser.entries[pos].name);
        else
            snprintf(dir, sizeof(dir), "%s/%s", app->browser_dir, app->browser.entries[pos].name);
        return music_filter_folder(&app->library, dir, out) && out->count > 0;
    }
    if (app->list_mode == LIST_GROUPS) {
        if (pos >= app->groups.count)
            return false;
        return music_filter_group(&app->library, app->group_kind,
                                  app->groups.entries[pos].name, out) && out->count > 0;
    }
    if (app->list_mode == LIST_CATEGORIES && pos == 0)
        return music_filter_all(&app->library, out) && out->count > 0;
    return false;
}

static void context_item_action(sonix_app_t *app, size_t idx)
{
    if (!app->user_enter_dispatch)
        return;
    if (app->context_is_node) {
        if (idx == 0u || idx == 1u) {
            music_index_list_t list = {0};
            if (collect_context_node_tracks(app, app->context_node_pos, &list)) {
                popup_close(app, false);
                if (idx == 1u) {
                    music_audio_set_mode(&app->audio, PLAY_MODE_SHUFFLE);
                    app->state_cfg.play_mode = PLAY_MODE_SHUFFLE;
                    state_commit(app, SONIX_PERSIST_CFG);
                }
                start_from_indices(app, &list, 0, 0);
            } else {
                notify("该目录下没有可播放歌曲");
                show_page(app, PAGE_LIST);
                restore_context_focus(app);
            }
            music_index_list_close(&list);
        } else if (idx == 2u) {
            music_index_list_t list = {0};
            if (collect_context_node_tracks(app, app->context_node_pos, &list)) {
                if (!app->audio.active) {
                    popup_close(app, false);
                    start_from_indices(app, &list, 0, 0);
                } else {
                    size_t added = 0;
                    for (size_t i = 0; i < list.count; ++i) {
                        char buf[1024];
                        if (music_library_copy_track(&app->library, list.indices[i],
                                                     buf, sizeof(buf), NULL) &&
                            music_audio_enqueue(&app->audio, buf, false))
                            ++added;
                    }
                    if (added)
                        state_commit(app, SONIX_PERSIST_QUEUE);
                    notify(added ? "已批量加入播放队列" : "无法加入播放队列");
                    show_page(app, PAGE_LIST);
                    restore_context_focus(app);
                }
            } else {
                notify("该目录下没有歌曲");
                show_page(app, PAGE_LIST);
                restore_context_focus(app);
            }
            music_index_list_close(&list);
        } else if (idx == 3u) {
            show_page(app, PAGE_LIST);
            restore_context_focus(app);
            if (app->context_focus_row < LIST_ROWS)
                lv_obj_send_event(app->list_rows[app->context_focus_row], LV_EVENT_CLICKED, NULL);
        } else {
            show_page(app, PAGE_LIST);
            restore_context_focus(app);
        }
        return;
    }
    if (idx == 0u) {
        popup_close(app, false);
        open_details_for_path(app, app->context_path);
    } else if (idx == 1u) {
        bool was_fav = sonix_state_is_fav(&app->state_cfg, app->context_path);
        sonix_state_toggle_fav(&app->state_cfg, app->context_path);
        bool is_fav = sonix_state_is_fav(&app->state_cfg, app->context_path);
        if (was_fav == is_fav)
            notify("收藏操作失败");
        else {
            state_commit(app, SONIX_PERSIST_FAVS);
            notify(is_fav ? "已添加到收藏" : "已取消收藏");
        }
        if (app->list_mode == LIST_FAVS)
            rebuild_favs(app);
        update_list(app);
        show_page(app, PAGE_LIST);
        restore_context_focus(app);
    } else if (idx == 2u || idx == 3u) {
        bool first = (idx == 2u);
        bool ok;
        if (app->list_mode == LIST_QUEUE) {
            unsigned slot = app->context_queue_pos < app->items.count && app->queue_slots
                                ? app->queue_slots[app->context_queue_pos] : UINT_MAX;
            int direction = first ? -1 : 1;
            ok = music_audio_move_order_pos(&app->audio, slot, direction);
            if (ok) {
                state_commit(app, SONIX_PERSIST_QUEUE);
                rebuild_active_queue(app);
                size_t moved = app->context_queue_pos;
                for (size_t i = 0; i < app->items.count; ++i)
                    if (app->queue_slots[i] == (unsigned)((int64_t)slot + direction)) {
                        moved = i;
                        break;
                    }
                app->list_offset = (moved / LIST_ROWS) * LIST_ROWS;
                app->context_focus_row = moved % LIST_ROWS;
                update_list(app);
            }
            notify(ok ? (first ? "已上移" : "已下移") : "只能调整队列中待播的歌曲");
        } else {
            ok = music_audio_enqueue(&app->audio, app->context_path, first);
            if (ok)
                state_commit(app, SONIX_PERSIST_QUEUE);
            notify(ok ? (first ? "已设为下一首" : "已加入播放队列") : "无法加入播放队列");
        }
        show_page(app, PAGE_LIST);
        restore_context_focus(app);
    } else if (idx == 4u && app->list_mode == LIST_QUEUE) {
        unsigned slot = app->context_queue_pos < app->items.count && app->queue_slots
                            ? app->queue_slots[app->context_queue_pos] : UINT_MAX;
        bool ok = music_audio_remove_order_pos(&app->audio, slot);
        if (ok) {
            state_commit(app, SONIX_PERSIST_QUEUE);
            rebuild_active_queue(app);
            update_list(app);
        }
        notify(ok ? "已从队列移除" : "不能移除正在播放或已播曲目");
        show_page(app, PAGE_LIST);
        restore_context_focus(app);
    } else if (idx == 5u && app->list_mode == LIST_QUEUE) {
        music_audio_clear_queue(&app->audio);
        state_commit(app, SONIX_PERSIST_QUEUE);
        rebuild_active_queue(app);
        update_list(app);
        notify("已清空播放队列");
        show_page(app, PAGE_LIST);
        restore_context_focus(app);
    } else {
        show_page(app, PAGE_LIST);
        restore_context_focus(app);
    }
}

static void format_ext_upper(const char *path, char *out, size_t out_sz)
{
    if (!out || out_sz == 0)
        return;
    const char *base = music_basename(path);
    const char *dot = strrchr(base, '.');
    if (!dot || !dot[1]) {
        snprintf(out, out_sz, "音频");
        return;
    }
    ++dot;
    size_t i = 0;
    for (; dot[i] && i + 1 < out_sz && i < 8; ++i) {
        char ch = dot[i];
        if (ch >= 'a' && ch <= 'z')
            ch = (char)(ch - 'a' + 'A');
        out[i] = ch;
    }
    out[i] = '\0';
}

static void set_context_info_line(lv_obj_t *obj, const char *text, int32_t width)
{
    char line[224];
    snprintf(line, sizeof(line), "%s", text);
    for (char *p = line; *p; ++p) {
        if (*p == '\r' || *p == '\n' || *p == '\t')
            *p = ' ';
    }
    /* These labels are populated while their parent is hidden. Measure
     * against the configured width instead of the last computed layout. */
    bool fits = text_fits_one_line(obj, line, width);
    lv_label_set_long_mode(obj, fits ? LV_LABEL_LONG_CLIP : LV_LABEL_LONG_SCROLL_CIRCULAR);
    if (fits)
        lv_label_set_text(obj, line);
    else
        marquee_set_overflow(obj, line);
}

static void populate_context_card(sonix_app_t *app, bool is_node, size_t pos, const char *track_path)
{
    if (!app->popup_thumb_img || !app->popup_thumb_icon ||
        !app->popup_title || !app->popup_info_sub || !app->popup_info_meta)
        return;

    lv_obj_add_flag(app->popup_thumb_img, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(app->popup_thumb_icon, LV_OBJ_FLAG_HIDDEN);

    char sub[224] = {0};
    char meta[128] = {0};

    if (!is_node) {
        lv_label_set_text(app->popup_thumb_icon, "♪");
        sonix_tags_t tags = {0};
        ssize_t idx = music_library_find_path(&app->library, track_path);
        if (idx >= 0)
            music_library_copy_track(&app->library, (size_t)idx, NULL, 0, &tags);

        const char *title = (tags.has_tags && tags.title[0]) ? tags.title : music_basename(track_path);
        marquee_set_text(app->popup_title, title);

        if (tags.artist[0] && tags.album[0])
            snprintf(sub, sizeof(sub), "%s - %s", tags.artist, tags.album);
        else if (tags.artist[0])
            snprintf(sub, sizeof(sub), "%s", tags.artist);
        else if (tags.album[0])
            snprintf(sub, sizeof(sub), "%s", tags.album);
        else
            snprintf(sub, sizeof(sub), "未知艺人");
        set_context_info_line(app->popup_info_sub, sub, sx(app, 256));

        char ext[16];
        format_ext_upper(track_path, ext, sizeof(ext));
        char cur[1024];
        unsigned dur = 0;
        if (music_audio_current_path(&app->audio, cur, sizeof(cur)) && !strcmp(cur, track_path))
            dur = atomic_load(&app->audio.duration);
        unsigned cnt = sonix_state_get_playcount(&app->state_cfg, track_path);
        if (dur > 0 && cnt > 0)
            snprintf(meta, sizeof(meta), "%s · %02u:%02u · 播放 %u 次", ext, dur / 60u, dur % 60u, cnt);
        else if (dur > 0)
            snprintf(meta, sizeof(meta), "%s · %02u:%02u", ext, dur / 60u, dur % 60u);
        else if (cnt > 0)
            snprintf(meta, sizeof(meta), "%s · 播放 %u 次", ext, cnt);
        else
            snprintf(meta, sizeof(meta), "%s", ext);
        set_context_info_line(app->popup_info_meta, meta, sx(app, 256));
        int cover_px = context_btn_count(app) > 5u ? 164 : 216;
        request_ctx_cover_async(app, track_path, sx(app, cover_px));
        return;
    }

    lv_label_set_text(app->popup_thumb_icon, "▤");
    const char *title = "文件夹";
    const char *kind_str = "曲库合集";
    if (app->list_mode == LIST_BROWSER && pos < app->browser.count) {
        title = app->browser.entries[pos].name ? app->browser.entries[pos].name : "文件夹";
        kind_str = "文件夹";
    } else if (app->list_mode == LIST_GROUPS && pos < app->groups.count) {
        title = app->groups.entries[pos].name ? app->groups.entries[pos].name : "分组";
        kind_str = group_kind_title(app->group_kind);
    } else if (app->list_mode == LIST_CATEGORIES) {
        title = "全部歌曲";
        kind_str = "曲库合集";
    }
    marquee_set_text(app->popup_title, title);
    set_context_info_line(app->popup_info_sub, kind_str, sx(app, 256));

    music_index_list_t list = {0};
    if (collect_context_node_tracks(app, pos, &list) && list.count > 0) {
        snprintf(meta, sizeof(meta), "共 %zu 首歌曲", list.count);
        char first_path[1024];
        if (music_library_copy_track(&app->library, list.indices[0], first_path, sizeof(first_path), NULL)) {
            int cover_px = context_btn_count(app) > 5u ? 164 : 216;
            request_ctx_cover_async(app, first_path, sx(app, cover_px));
        }
    } else {
        snprintf(meta, sizeof(meta), "共 0 首歌曲");
    }
    music_index_list_close(&list);
    set_context_info_line(app->popup_info_meta, meta, sx(app, 256));
}

size_t context_btn_count(const sonix_app_t *app)
{
    if (app->context_is_node)
        return 5u;
    return app->list_mode == LIST_QUEUE ? 7u : 5u;
}

static void open_exit_confirm(sonix_app_t *app, bool is_scan_cancel);

void long_back(void *user)
{
    sonix_app_t *app = user;
    if (app->volume.visible || app->scan_modal_open || app->exit_open ||
        app->setting_edit_open || app->popup_kind != MENU_NONE || app->seek_editing)
        return;
    volume_open(app);
}

void long_context(void *user)
{
    sonix_app_t *app = user;
    if (app->volume.visible || app->scan_modal_open || app->scan_blocking || app->exit_open ||
        app->setting_edit_open || app->popup_kind != MENU_NONE || app->seek_editing)
        return;
    if (app->page == PAGE_PLAYER) {
        open_player_menu(app, false);
        return;
    }
    if (app->page == PAGE_SEARCH) {
        open_search_menu(app);
        return;
    }
    if (app->page != PAGE_LIST || app->list_mode == LIST_CATEGORIES || app->list_mode == LIST_GUIDE ||
        app->list_mode == LIST_SETTINGS)
        return;
    lv_obj_t *focused = lv_group_get_focused(app->nav.group);
    for (size_t row = 0; row < LIST_ROWS; ++row)
        if (focused == app->list_rows[row]) {
            app->context_focus_row = row;
            break;
        }
    if (!selected_list_path(app, app->context_path)) {
        size_t pos = app->list_offset + app->context_focus_row;
        if (is_context_node_row(app, pos)) {
            app->context_is_node = true;
            app->context_node_pos = pos;
            populate_context_card(app, true, pos, NULL);
            lv_label_set_text(app->popup_labels[0], "播放全部");
            lv_label_set_text(app->popup_labels[1], "随机播放");
            lv_label_set_text(app->popup_labels[2], "加入播放队列");
            lv_label_set_text(app->popup_labels[3],
                              app->list_mode == LIST_BROWSER ? "打开目录" : "查看歌曲");
            lv_label_set_text(app->popup_labels[4], "返回");
            popup_open(app, MENU_CONTEXT, 5u, 0u);
            return;
        }
        notify("请先选中一首歌曲");
        return;
    }
    app->context_is_node = false;
    populate_context_card(app, false, 0, app->context_path);
    lv_label_set_text(app->popup_labels[0], "歌曲详情");
    bool is_fav = sonix_state_is_fav(&app->state_cfg, app->context_path);
    lv_label_set_text(app->popup_labels[1], is_fav ? "取消收藏" : "添加到收藏");
    bool queue_row = app->list_mode == LIST_QUEUE;
    app->context_queue_pos = app->list_offset + app->context_focus_row;
    lv_label_set_text(app->popup_labels[2], queue_row ? "队列中上移" : "下一首播放");
    lv_label_set_text(app->popup_labels[3], queue_row ? "队列中下移" : "加入播放队列");
    if (queue_row) {
        lv_label_set_text(app->popup_labels[4], "从队列移除");
        lv_label_set_text(app->popup_labels[5], "清空播放队列");
        lv_label_set_text(app->popup_labels[6], "返回");
    } else {
        lv_label_set_text(app->popup_labels[4], "返回");
    }
    popup_open(app, MENU_CONTEXT, queue_row ? 7u : 5u,
               app->list_mode == LIST_FAVS ? 1u : 0u);
}

void back(sonix_app_t *app)
{
    if (app->exit_open) {
        close_exit_menu(app);
        return;
    }
    if (app->scan_modal_open) {
        bool active = atomic_load(&app->library.scanning) || atomic_load(&app->library.indexing);
        lib_scan_stage_t st = (lib_scan_stage_t)atomic_load(&app->library.scan_stage);
        if (!active && st == LIB_STAGE_DONE) {
            app->scan_blocking = false;
            close_scan_modal(app);
        } else {
            open_exit_confirm(app, true);
        }
        return;
    }
    if (app->setting_edit_open) {
        setting_edit_close(app, false);
        return;
    }
    if (app->popup_kind != MENU_NONE) {
        popup_menu_kind_t k = app->popup_kind;
        if (k == MENU_PLAY_TOOLS) {
            app->more_quick = false;
            update_more_overlay(app);
            popup_open(app, MENU_MORE, MORE_ITEMS, 7u);
        } else if (k == MENU_MORE) {
            close_more_overlay(app);
        } else if (k == MENU_CONTEXT) {
            show_page(app, PAGE_LIST);
            restore_context_focus(app);
        } else {
            popup_close(app, true);
        }
        return;
    }
    if (app->page == PAGE_LIST && app->list_mode != LIST_GUIDE && app->quick_return_player) {
        app->quick_return_player = false;
        show_page(app, PAGE_PLAYER);
        lv_group_focus_obj(app->play_btn);
        return;
    }
    if (app->page == PAGE_LIST && app->list_mode == LIST_SETTINGS && app->bench_active) {
        atomic_store(&app->bench_cancel, true);
        pthread_join(app->bench_thread, NULL);
        app->bench_active = false;
        snprintf(app->bench_status_text, sizeof(app->bench_status_text), "测试已取消");
    }
    if (app->page == PAGE_SEARCH) {
        show_page(app, PAGE_LIST);
        return;
    }
    if (app->page == PAGE_LIST && app->list_mode == LIST_SEARCH) {
        nav_stack_clear(app);
        show_page(app, PAGE_HOME);
        return;
    }
    if (nav_pop_restore(app))
        return;

    if (app->page == PAGE_DETAILS) {
        page_t return_page = app->details_return;
        show_page(app, return_page);
        if (return_page == PAGE_LIST)
            restore_context_focus(app);
    } else if (app->page == PAGE_PLAYER) {
        page_t return_page = app->player_return;
        size_t focus_row = app->list_focus_row;
        show_page(app, return_page);
        if (return_page == PAGE_LIST && focus_row < LIST_ROWS &&
            !lv_obj_has_flag(app->list_rows[focus_row], LV_OBJ_FLAG_HIDDEN))
            lv_group_focus_obj(app->list_rows[focus_row]);
    } else if (app->page == PAGE_LIST) {
        if (app->list_mode == LIST_GROUP_TRACKS) {
            open_groups(app, app->group_kind, group_kind_title(app->group_kind));
        } else if (app->list_mode == LIST_BROWSER && app->browser_dir && app->library.root &&
                   strcmp(app->browser_dir, app->library.root) != 0) {
            char *parent = strdup(app->browser_dir);
            if (parent) {
                char child_name[256];
                snprintf(child_name, sizeof(child_name), "%s", music_basename(app->browser_dir));
                char *slash = strrchr(parent, '/');
                if (slash && slash > parent)
                    *slash = 0;
                if (!open_browser_at(app, parent, child_name, 0u, 0u))
                    notify("无法返回上层目录");
            }
        } else if (app->list_mode == LIST_GROUPS) {
            open_categories(app);
        } else {
            show_page(app, PAGE_HOME);
        }
    } else {
        open_exit_confirm(app, false);
    }
}

void nav_back(void *user) { back(user); }

unsigned volume_get(void *user)
{
    sonix_app_t *app = user;
    return atomic_load(&app->audio.volume);
}

void volume_set(void *user, unsigned value)
{
    sonix_app_t *app = user;
    atomic_store(&app->audio.volume, value);
    app->state_cfg.volume = value;
    app->volume_dirty = true;
    update_settings(app);
}

void volume_open(void *user)
{
    sonix_app_t *app = user;
    if (app->scan_modal_open || app->popup_kind != MENU_NONE ||
        app->exit_open || app->setting_edit_open || app->seek_editing)
        return;
    epass_volume_overlay_show(&app->volume);
}

static void repeat_cb(lv_event_t *event)
{
    (void)event;
    sonix_app_t *app = current_app;
    play_mode_t next = music_audio_cycle_mode(&app->audio);
    app->state_cfg.play_mode = next;
    state_commit(app, SONIX_PERSIST_CFG);
    notify(mode_name(next));
}

static void prev_cb(lv_event_t *event)
{
    (void)event;
    sonix_app_t *app = current_app;
    if (!music_audio_prev(&app->audio))
        notify("已是队列首曲");
}

static void next_cb(lv_event_t *event)
{
    (void)event;
    sonix_app_t *app = current_app;
    if (!music_audio_next(&app->audio))
        notify("已是队列末曲");
}

static void play_cb(lv_event_t *event)
{
    (void)event;
    sonix_app_t *app = current_app;
    int state = atomic_load(&app->audio.state);
    if (!app->audio.active || state >= MUSIC_FINISHED) {
        if (!music_audio_reopen(&app->audio))
            open_player_cb(NULL);
    } else {
        atomic_store(&app->audio.pause, !atomic_load(&app->audio.pause));
        state_commit(app, SONIX_PERSIST_CFG);
    }
}

/* ---- UI Construction ---- */

static lv_obj_t *menu_tile(sonix_app_t *app, lv_obj_t *grid, int x, int y,
                           int height, const char *name, const lv_image_dsc_t *art,
                           lv_event_cb_t callback)
{
    lv_obj_t *tile = box(grid, sx(app, x), sy(app, y), sx(app, 153),
                         sy(app, height), sx(app, 12), 0x303030);
    lv_obj_t *tile_icon = icon(tile, art, sx(app, 20), sy(app, 3));
    if (art == &icon_search) {
        lv_image_set_scale(tile_icon, 500);
        lv_obj_set_pos(tile_icon, sx(app, 60), sy(app, 24));
    } else if (height <= 110) {
        lv_image_set_scale(tile_icon, 140);
        lv_obj_set_pos(tile_icon, sx(app, 20), sy(app, -15));
    } else {
        lv_image_set_scale(tile_icon, 180);
    }
    lv_obj_t *caption = label(tile, app->font_body, 0xffffff,
                              sx(app, 8), sy(app, height - 35), sx(app, 137),
                              sy(app, 30), name);
    lv_obj_set_style_text_align(caption, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_add_event_cb(tile, callback, LV_EVENT_CLICKED, NULL);
    return tile;
}

void home_ui(sonix_app_t *app)
{
    static const char *const names[HOME_TILES] = {
        "全部歌曲", "分类", "收藏", "常听",
        "播放队列", "文件浏览", "搜索", "设置"
    };
    static const lv_image_dsc_t *const icons[HOME_TILES] = {
        &icon_menu_all, &icon_menu_album, &icon_menu_favourites,
        &icon_menu_most_played, &icon_menu_playlist, &icon_menu_explorer,
        &icon_search, &icon_menu_genre,
    };
    app->home = box(lv_screen_active(), 0, 0, app->platform.width,
                    app->platform.height, 0, 0x242424);
    label(app->home, app->font_large, 0xffffff, sx(app, 20), sy(app, 30),
          sx(app, 320), sy(app, 44), "音乐");
    app->home_status = label(app->home, app->font_mini, 0xa0a0a0,
                             sx(app, 20), sy(app, 76), sx(app, 320), sy(app, 22), "");

    lv_obj_t *grid = box(app->home, 0, sy(app, 104), app->platform.width,
                         sy(app, 478), 0, 0x242424);
    lv_obj_add_flag(grid, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(grid, LV_DIR_VER);
    for (unsigned i = 0; i < HOME_TILES; ++i) {
        int x = 20 + (int)(i % 2) * 167;
        int y = 6 + (int)(i / 2) * 118;
        app->home_tiles[i] = menu_tile(app, grid, x, y, 108,
                                       names[i], icons[i], home_tile_cb);
    }
    app->home_mini = box(app->home, sx(app, 12), sy(app, 585), sx(app, 336),
                         sy(app, 46), sx(app, 12), 0x303030);
    app->home_mini_label = label(app->home_mini, app->font_small, 0xffffff,
                                 sx(app, 18), sy(app, 10), sx(app, 300), sy(app, 28),
                                 "正在播放  ·  打开播放页");
    lv_obj_add_event_cb(app->home_mini, open_player_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_flag(app->home_mini, LV_OBJ_FLAG_HIDDEN);
}

void list_ui(sonix_app_t *app)
{
    /* Neutral charcoal body (RGB565 green-free) */
    app->tracks = box(lv_screen_active(), 0, 0, app->platform.width,
                      app->platform.height, 0, 0x181818);

    /* Top header bar: darker gray */
    lv_obj_t *hdr = box(app->tracks, 0, 0, app->platform.width, sy(app, 48), 0, 0x101010);
    app->list_heading = label(hdr, app->font_large, 0xffffff,
                              sx(app, 14), sy(app, 6), sx(app, 186), sy(app, 36),
                              "全部歌曲");
    lv_label_set_long_mode(app->list_heading, LV_LABEL_LONG_DOT);
    app->list_idx_lbl = label(hdr, app->font_small, 0x9ea8b8,
                              sx(app, 204), sy(app, 14), sx(app, 66), sy(app, 24), "");
    lv_obj_set_style_text_align(app->list_idx_lbl, LV_TEXT_ALIGN_RIGHT, 0);
    app->list_page = label(hdr, app->font_small, 0xb8b8b8,
                           sx(app, 274), sy(app, 14), sx(app, 72), sy(app, 24), "");
    lv_obj_set_style_text_align(app->list_page, LV_TEXT_ALIGN_RIGHT, 0);

    /* Top selected-track info panel (expanded height + 18px title + 14px mini metadata) */
    app->list_info_panel = box(app->tracks, 0, sy(app, 48),
                               app->platform.width, sy(app, 68), 0, 0x141414);
    lv_obj_t *info = app->list_info_panel;
    box(info, 0, sy(app, 67), app->platform.width, 1, 0, 0x222222);
    app->list_info_title = label(info, app->font_body, 0xffffff,
                                 sx(app, 14), sy(app, 8), sx(app, 332), sy(app, 26), "");
    lv_label_set_long_mode(app->list_info_title, LV_LABEL_LONG_SCROLL_CIRCULAR);
    app->list_scope_lbl = label(info, app->font_small, 0xb8b8b8,
                                sx(app, 254), sy(app, 10), sx(app, 92), sy(app, 22), "");
    lv_obj_set_style_text_align(app->list_scope_lbl, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_add_flag(app->list_scope_lbl, LV_OBJ_FLAG_HIDDEN);
    app->list_info_meta = label(info, app->font_mini, 0xa8a8a8,
                                sx(app, 14), sy(app, 41), sx(app, 234), sy(app, 20), "");
    lv_label_set_long_mode(app->list_info_meta, LV_LABEL_LONG_DOT);
    app->list_status = label(info, app->font_mini, 0x888888,
                              sx(app, 254), sy(app, 41), sx(app, 92), sy(app, 20), "");
    lv_obj_set_style_text_align(app->list_status, LV_TEXT_ALIGN_RIGHT, 0);

    /* Spaced track rows (11 per page) with unified focus outline */
    for (unsigned i = 0; i < LIST_ROWS; ++i) {
        app->list_rows[i] = box(app->tracks, sx(app, 10), sy(app, 122 + i * 42),
                                sx(app, 336), sy(app, 37), sx(app, 6), 0x202020);
        lv_obj_set_style_bg_color(app->list_rows[i], lv_color_hex(0x292929), LV_STATE_FOCUSED);

        app->list_names[i] = label(app->list_rows[i], app->font_body, 0xffffff,
                                   sx(app, 12), sy(app, 4), sx(app, 312),
                                   sy(app, 28), "");
        lv_label_set_long_mode(app->list_names[i], LV_LABEL_LONG_DOT);
        app->list_values[i] = label(app->list_rows[i], app->font_small, 0x9bc8ff,
                                    sx(app, 188), sy(app, 7), sx(app, 136),
                                    sy(app, 22), "");
        lv_obj_set_style_text_align(app->list_values[i], LV_TEXT_ALIGN_RIGHT, 0);
        lv_label_set_long_mode(app->list_values[i], LV_LABEL_LONG_DOT);
        lv_obj_add_flag(app->list_values[i], LV_OBJ_FLAG_HIDDEN);

        lv_obj_add_event_cb(app->list_rows[i], row_cb, LV_EVENT_CLICKED, NULL);
        lv_obj_add_event_cb(app->list_rows[i], row_focus_cb, LV_EVENT_FOCUSED, NULL);
    }

    /* Subtle right-edge scrollbar thumb */
    app->list_scroll_thumb = box(app->tracks, sx(app, 353), sy(app, 124),
                                 sx(app, 3), sy(app, 80), sx(app, 2), 0x525252);
    lv_obj_add_flag(app->list_scroll_thumb, LV_OBJ_FLAG_HIDDEN);

    /* Bottom mini now-playing bar: slightly lowered to give second info bar room */
    app->list_mini = box(app->tracks, sx(app, 10), sy(app, 590), sx(app, 336),
                         sy(app, 38), sx(app, 6), 0x101010);
    lv_obj_set_style_bg_color(app->list_mini, lv_color_hex(0x181818), LV_STATE_FOCUSED);
    lv_obj_set_style_border_width(app->list_mini, 1, 0);
    lv_obj_set_style_border_color(app->list_mini, lv_color_hex(0x2d2d2d), 0);
    lv_obj_t *note_wrap = lv_obj_create(app->list_mini);
    lv_obj_set_pos(note_wrap, sx(app, 10), sy(app, 7));
    lv_obj_set_size(note_wrap, sx(app, 24), sy(app, 24));
    lv_obj_set_style_bg_opa(note_wrap, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(note_wrap, 0, 0);
    lv_obj_set_style_pad_all(note_wrap, 0, 0);
    lv_obj_remove_flag(note_wrap, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *note = lv_image_create(note_wrap);
    lv_image_set_src(note, &icon_music_note);
    lv_image_set_scale(note, 48);
    lv_obj_center(note);
    lv_obj_set_style_image_recolor(note, lv_color_hex(0xd8d8d8), 0);
    lv_obj_set_style_image_recolor_opa(note, LV_OPA_COVER, 0);

    app->list_mini_label = label(app->list_mini, app->font_small, 0xffffff,
                                 sx(app, 42), sy(app, 7), sx(app, 282), sy(app, 24),
                                 "正在播放 · 打开播放页");
    lv_label_set_long_mode(app->list_mini_label, LV_LABEL_LONG_DOT);
    lv_obj_add_event_cb(app->list_mini, open_player_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_flag(app->list_mini, LV_OBJ_FLAG_HIDDEN);
}

void search_ui(sonix_app_t *app)
{
    static const char *const key_chars = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
    app->search_page = box(lv_screen_active(), 0, sy(app, 415),
                           app->platform.width, sy(app, 225), 0, 0x242831);
    lv_obj_set_style_border_width(app->search_page, sy(app, 2), 0);
    lv_obj_set_style_border_side(app->search_page, LV_BORDER_SIDE_TOP, 0);
    lv_obj_set_style_border_color(app->search_page, lv_color_hex(0x5e89bb), 0);

    app->search_input_box = box(app->search_page, sx(app, 11), sy(app, 9),
                                sx(app, 337), sy(app, 36), sx(app, 8), 0x161a22);
    lv_obj_set_style_border_width(app->search_input_box, 1, 0);
    lv_obj_set_style_border_color(app->search_input_box, lv_color_hex(0x465870), 0);
    app->search_input_icon = lv_image_create(app->search_input_box);
    lv_image_set_src(app->search_input_icon, &icon_search);
    lv_image_set_scale(app->search_input_icon, 140);
    lv_obj_set_style_image_recolor_opa(app->search_input_icon, LV_OPA_COVER, 0);
    lv_obj_set_style_image_recolor(app->search_input_icon, lv_color_hex(0x7c8ea6), 0);
    lv_obj_align(app->search_input_icon, LV_ALIGN_LEFT_MID, sx(app, 12), 0);
    app->search_query_lbl = label(app->search_input_box, app->font_body, 0x7c8899,
                                  sx(app, 38), sy(app, 5), sx(app, 289), sy(app, 26),
                                  "输入拼音 / 首字母 / 关键词");

    app->search_close_btn = box(app->search_page, sx(app, 11 + 8 * 34), sy(app, 54 + 3 * 43),
                                sx(app, 31), sy(app, 37), sx(app, 5), 0x465164);
    app->search_close_pts[0][0] = (lv_point_precise_t){sx(app, 10), sy(app, 13)};
    app->search_close_pts[0][1] = (lv_point_precise_t){sx(app, 21), sy(app, 24)};
    app->search_close_pts[1][0] = (lv_point_precise_t){sx(app, 21), sy(app, 13)};
    app->search_close_pts[1][1] = (lv_point_precise_t){sx(app, 10), sy(app, 24)};
    for (int i = 0; i < 2; ++i) {
        lv_obj_t *ln = lv_line_create(app->search_close_btn);
        lv_line_set_points(ln, app->search_close_pts[i], 2);
        lv_obj_set_style_line_width(ln, 2, 0);
        lv_obj_set_style_line_rounded(ln, true, 0);
        lv_obj_set_style_line_color(ln, lv_color_hex(0xffffff), 0);
        app->search_close_lines[i] = ln;
    }
    lv_obj_add_event_cb(app->search_close_btn, search_close_cb, LV_EVENT_CLICKED, NULL);

    app->search_bksp_btn = box(app->search_page, sx(app, 11 + 6 * 34), sy(app, 54 + 3 * 43),
                               sx(app, 31), sy(app, 37), sx(app, 5), 0x343944);
    lv_obj_t *bl = label(app->search_bksp_btn, app->font_small, 0xffffff,
                         sx(app, 0), sy(app, 7), sx(app, 31), sy(app, 24), "退");
    lv_obj_set_style_text_align(bl, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_add_event_cb(app->search_bksp_btn, search_bksp_cb, LV_EVENT_CLICKED, NULL);

    app->search_clear_btn = box(app->search_page, sx(app, 11 + 7 * 34), sy(app, 54 + 3 * 43),
                                sx(app, 31), sy(app, 37), sx(app, 5), 0x343944);
    lv_obj_t *cl = label(app->search_clear_btn, app->font_small, 0xffffff,
                         sx(app, 0), sy(app, 7), sx(app, 31), sy(app, 24), "清");
    lv_obj_set_style_text_align(cl, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_add_event_cb(app->search_clear_btn, search_clear_cb, LV_EVENT_CLICKED, NULL);

    app->search_scope_btn = box(app->search_page, sx(app, 11 + 9 * 34), sy(app, 54 + 3 * 43),
                                sx(app, 31), sy(app, 37), sx(app, 5), 0x343944);
    lv_obj_t *ml = label(app->search_scope_btn, app->font_small, 0xffffff,
                         sx(app, 0), sy(app, 6), sx(app, 31), sy(app, 25), "...");
    lv_obj_set_style_text_align(ml, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_add_event_cb(app->search_scope_btn, search_scope_cb, LV_EVENT_CLICKED, NULL);

    for (int i = 0; i < 36; ++i) {
        int col = i % 10;
        int row = i / 10;
        lv_obj_t *k = box(app->search_page, sx(app, 11 + col * 34), sy(app, 54 + row * 43),
                          sx(app, 31), sy(app, 37), sx(app, 5), 0x343944);
        char text[2] = {key_chars[i], '\0'};
        lv_obj_t *kl = label(k, app->font_small, 0xffffff, sx(app, 0), sy(app, 6),
                             sx(app, 31), sy(app, 25), text);
        lv_obj_set_style_text_align(kl, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_add_event_cb(k, search_key_cb, LV_EVENT_CLICKED,
                            (void *)(intptr_t)(unsigned char)key_chars[i]);
        app->search_keys[i] = k;
    }
    for (size_t i = 0; i < SEARCH_BTNS; ++i) {
        lv_obj_t *key = i < 36u ? app->search_keys[i]
                        : i == 36u ? app->search_bksp_btn
                        : i == 37u ? app->search_clear_btn
                        : i == 38u ? app->search_close_btn : app->search_scope_btn;
        lv_obj_set_style_bg_color(key, lv_color_hex(0x9bc8ff), LV_STATE_FOCUSED);
        lv_obj_set_style_outline_width(key, 0, LV_STATE_FOCUSED);
        lv_obj_add_event_cb(key, search_focus_color_cb, LV_EVENT_FOCUSED, NULL);
        lv_obj_add_event_cb(key, search_focus_color_cb, LV_EVENT_DEFOCUSED, NULL);
    }
    lv_obj_add_flag(app->search_page, LV_OBJ_FLAG_HIDDEN);
}

static lv_obj_t *control(sonix_app_t *app, int x, int w, bool disc,
                          const lv_image_dsc_t *glyph, lv_obj_t **glyph_out,
                          lv_event_cb_t callback)
{
    lv_obj_t *button = box(app->player, sx(app, x), sy(app, 529), sx(app, w),
                           sy(app, w), sx(app, disc ? w / 2 : 0),
                           disc ? 0xffffff : 0x1e1e1e);
    lv_obj_t *img = lv_image_create(button);
    lv_image_set_src(img, glyph);
    lv_obj_center(img);
    if (disc) {
        lv_obj_set_style_image_recolor(img, lv_color_hex(0x242424), 0);
        lv_obj_set_style_image_recolor_opa(img, LV_OPA_COVER, 0);
    }
    if (glyph_out)
        *glyph_out = img;
    lv_obj_add_event_cb(button, callback, LV_EVENT_CLICKED, NULL);
    return button;
}

void player_ui(sonix_app_t *app)
{
    app->player = box(lv_screen_active(), 0, 0, app->platform.width,
                      app->platform.height, 0, 0x242424);
    lv_obj_t *cover_area = box(app->player, 0, 0, app->platform.width,
                               sy(app, 360), 0, 0x1e1e1e);
    app->player_cover_area = cover_area;
    app->player_cover_icon = lv_image_create(cover_area);
    lv_image_set_src(app->player_cover_icon, &icon_music_note);
    lv_obj_center(app->player_cover_icon);
    lv_obj_set_style_image_recolor(app->player_cover_icon, lv_color_hex(0xa0a0a0), 0);
    lv_obj_set_style_image_recolor_opa(app->player_cover_icon, LV_OPA_COVER, 0);

    app->player_cover_img = lv_image_create(cover_area);
    lv_obj_center(app->player_cover_img);
    lv_obj_add_flag(app->player_cover_img, LV_OBJ_FLAG_HIDDEN);

    app->player_cover_vis_img = lv_image_create(cover_area);
    lv_obj_center(app->player_cover_vis_img);
    lv_obj_add_flag(app->player_cover_vis_img, LV_OBJ_FLAG_HIDDEN);

    app->player_cover_blur_img = lv_image_create(cover_area);
    lv_obj_center(app->player_cover_blur_img);
    lv_obj_add_flag(app->player_cover_blur_img, LV_OBJ_FLAG_HIDDEN);

    app->lyrics_scrim = box(cover_area, 0, 0, app->platform.width, sy(app, 360), 0, 0x000000);
    lv_obj_set_style_bg_opa(app->lyrics_scrim, 0, 0);
    lv_obj_add_flag(app->lyrics_scrim, LV_OBJ_FLAG_HIDDEN);

    app->lyrics_box = box(cover_area, 0, 0, app->platform.width, sy(app, 360), 0, 0x000000);
    lv_obj_set_style_bg_opa(app->lyrics_box, LV_OPA_TRANSP, 0);
    lv_obj_remove_flag(app->lyrics_box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(app->lyrics_box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(app->lyrics_box, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_hor(app->lyrics_box, sx(app, 18), 0);
    lv_obj_set_style_pad_ver(app->lyrics_box, sy(app, 16), 0);
    lv_obj_set_style_pad_row(app->lyrics_box, sy(app, 10), 0);
    for (int i = 0; i < LYRICS_VIEW_LINES; ++i) {
        int dist = i - (LYRICS_VIEW_LINES / 2);
        if (dist < 0)
            dist = -dist;
        bool center = (dist == 0);
        uint32_t col = center ? 0xffffff : (dist == 1 ? 0xd0d0d0 : 0x909090);
        app->lyrics_labels[i] = lv_label_create(app->lyrics_box);
        lv_obj_set_width(app->lyrics_labels[i], sx(app, 324));
        lv_obj_set_height(app->lyrics_labels[i], LV_SIZE_CONTENT);
        lv_obj_set_style_text_font(app->lyrics_labels[i],
                                   center ? app->font_body : app->font_small, 0);
        lv_obj_set_style_text_color(app->lyrics_labels[i], lv_color_hex(col), 0);
        lv_obj_set_style_text_align(app->lyrics_labels[i], LV_TEXT_ALIGN_CENTER, 0);
        lv_label_set_long_mode(app->lyrics_labels[i], LV_LABEL_LONG_WRAP);
        lv_label_set_text(app->lyrics_labels[i], "");
    }
    app->lyrics_image = lv_image_create(app->lyrics_box);
    lv_obj_add_flag(app->lyrics_image, LV_OBJ_FLAG_IGNORE_LAYOUT | LV_OBJ_FLAG_HIDDEN);
    app->lyrics_canvas = lv_canvas_create(app->lyrics_box);
    lv_obj_add_flag(app->lyrics_canvas, LV_OBJ_FLAG_IGNORE_LAYOUT | LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(app->lyrics_box, LV_OBJ_FLAG_HIDDEN);

    box(app->player, 0, sy(app, 360), app->platform.width, sy(app, 280), 0, 0x1e1e1e);
    app->player_title = label(app->player, app->font_large, 0xffffff,
                              sx(app, 20), sy(app, 381), sx(app, 320), sy(app, 42), "无歌曲");
    lv_label_set_long_mode(app->player_title, LV_LABEL_LONG_SCROLL_CIRCULAR);
    app->player_detail = label(app->player, app->font_small, 0xa0a0a0,
                               sx(app, 20), sy(app, 425), sx(app, 320), sy(app, 26), "");
    lv_label_set_long_mode(app->player_detail, LV_LABEL_LONG_SCROLL_CIRCULAR);
    app->player_progress = lv_bar_create(app->player);
    lv_obj_set_pos(app->player_progress, sx(app, 20), sy(app, 473));
    lv_obj_set_size(app->player_progress, sx(app, 320), sy(app, 8));
    lv_bar_set_range(app->player_progress, 0, 1000);
    lv_obj_set_style_bg_color(app->player_progress, lv_color_hex(0x34404b), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(app->player_progress, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(app->player_progress, lv_color_hex(0x3584e4), LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(app->player_progress, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_outline_width(app->player_progress, 2, LV_STATE_FOCUSED);
    lv_obj_set_style_outline_color(app->player_progress, lv_color_hex(0x62a0ea), LV_STATE_FOCUSED);
    lv_obj_set_style_outline_pad(app->player_progress, 3, LV_STATE_FOCUSED);
    lv_obj_add_flag(app->player_progress, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(app->player_progress, progress_cb, LV_EVENT_CLICKED, NULL);
    app->player_time = label(app->player, app->font_small, 0xa0a0a0,
                              sx(app, 20), sy(app, 491), sx(app, 105), sy(app, 27), "00:00");
    app->player_total = label(app->player, app->font_small, 0xa0a0a0,
                               sx(app, 240), sy(app, 491), sx(app, 100), sy(app, 27), "--:--");
    lv_obj_set_style_text_align(app->player_total, LV_TEXT_ALIGN_RIGHT, 0);
    app->repeat_btn = control(app, 8, 50, false, &icon_repeat_off,
                              &app->player_repeat_icon, repeat_cb);
    app->prev_btn = control(app, 69, 64, false, &icon_skip_back, NULL, prev_cb);
    app->play_btn = control(app, 140, 80, true, &icon_play, &app->player_play_icon, play_cb);
    app->next_btn = control(app, 227, 64, false, &icon_skip_forward, NULL, next_cb);
    app->more_btn = control(app, 302, 50, false, &icon_ellipsis_vertical, NULL, open_more_cb);
    app->player_status = label(app->player, app->font_small, 0xa0a0a0,
                               sx(app, 20), sy(app, 612), sx(app, 320), sy(app, 24), "");
    lv_obj_set_style_text_align(app->player_status, LV_TEXT_ALIGN_CENTER, 0);
}

static void popup_open(sonix_app_t *app, popup_menu_kind_t kind, size_t count, size_t focus_idx)
{
    if (!app->popup_overlay || count == 0 || count > POPUP_MAX_ITEMS)
        return;
    cursor_cancel(app);
    epass_adjust_cancel(&app->details_adjust);
    epass_adjust_cancel(&app->editor.hold);
    app->popup_prev_focus = (kind == MENU_QUICK && app->nav.group)
                                ? lv_group_get_focused(app->nav.group) : NULL;
    app->popup_kind = kind;
    app->popup_count = count;

    bool is_ctx = (kind == MENU_CONTEXT);
    lv_obj_set_flag(app->popup_thumb_box, LV_OBJ_FLAG_HIDDEN, !is_ctx);
    lv_obj_set_flag(app->popup_info_sub, LV_OBJ_FLAG_HIDDEN, !is_ctx);
    lv_obj_set_flag(app->popup_info_meta, LV_OBJ_FLAG_HIDDEN, !is_ctx);
    if (is_ctx) {
        int cover_px = count > 5u ? 164 : 216;
        lv_obj_set_size(app->popup_thumb_box, sx(app, cover_px), sy(app, cover_px));
        lv_obj_set_size(app->popup_thumb_img, sx(app, cover_px), sy(app, cover_px));
        lv_obj_set_pos(app->popup_thumb_icon, 0, sy(app, (cover_px - 32) / 2));
        lv_obj_set_width(app->popup_thumb_icon, sx(app, cover_px));
        lv_label_set_long_mode(app->popup_title, LV_LABEL_LONG_SCROLL_CIRCULAR);
        lv_obj_set_height(app->popup_title, sy(app, 26));
        lv_obj_set_style_pad_row(app->popup_overlay, sy(app, 4), 0);
    } else {
        lv_label_set_long_mode(app->popup_title, LV_LABEL_LONG_WRAP);
        lv_obj_set_height(app->popup_title, LV_SIZE_CONTENT);
        lv_obj_set_style_pad_row(app->popup_overlay, sy(app, 5), 0);
    }
    lv_obj_set_style_text_align(app->popup_title,
                                is_ctx ? LV_TEXT_ALIGN_CENTER : LV_TEXT_ALIGN_LEFT, 0);
    lv_obj_set_style_text_color(app->popup_title,
                                lv_color_hex(is_ctx ? 0xffffff : 0xaeb7c2), 0);
    lv_obj_set_style_border_color(app->popup_overlay,
                                  lv_color_hex(kind == MENU_SEARCH ? 0x5e89bb : 0x3e424a), 0);
    for (size_t i = 0; i < POPUP_MAX_ITEMS; ++i) {
        lv_obj_set_flag(app->popup_btns[i], LV_OBJ_FLAG_HIDDEN, i >= count);
        lv_obj_set_height(app->popup_btns[i], sy(app, is_ctx ? 34 : 36));
        lv_obj_set_y(app->popup_labels[i], sy(app, is_ctx ? 3 : 4));
    }

    lv_obj_remove_flag(app->popup_overlay, LV_OBJ_FLAG_HIDDEN);
    lv_obj_update_layout(app->popup_overlay);
    if (kind == MENU_SEARCH)
        lv_obj_set_pos(app->popup_overlay, sx(app, 40), sy(app, 118));
    else
        lv_obj_center(app->popup_overlay);
    lv_obj_move_foreground(app->popup_overlay);

    epass_nav_begin_page(&app->nav);
    for (size_t i = 0; i < count; ++i)
        epass_nav_add(&app->nav, app->popup_btns[i]);
    if (focus_idx >= count)
        focus_idx = 0u;
    lv_group_focus_obj(app->popup_btns[focus_idx]);
}

void popup_close(sonix_app_t *app, bool restore_focus)
{
    if (app->popup_kind == MENU_NONE)
        return;
    popup_menu_kind_t was = app->popup_kind;
    lv_obj_t *prev = app->popup_prev_focus;
    cursor_cancel(app);
    app->popup_kind = MENU_NONE;
    app->popup_count = 0;
    app->popup_prev_focus = NULL;
    if (app->popup_overlay)
        lv_obj_add_flag(app->popup_overlay, LV_OBJ_FLAG_HIDDEN);
    if (!restore_focus)
        return;
    populate_page_nav(app, app->page);
    if (was == MENU_QUICK) {
        if (app->page == PAGE_LIST) {
            size_t row = app->list_focus_row;
            while (row > 0 && lv_obj_has_flag(app->list_rows[row], LV_OBJ_FLAG_HIDDEN))
                --row;
            if (!lv_obj_has_flag(app->list_rows[row], LV_OBJ_FLAG_HIDDEN)) {
                lv_group_focus_obj(app->list_rows[row]);
                set_list_focus(app, row);
            }
        } else if (prev && !lv_obj_has_flag(prev, LV_OBJ_FLAG_HIDDEN)) {
            lv_group_focus_obj(prev);
            lv_obj_scroll_to_view(prev, LV_ANIM_OFF);
        }
    }
}

typedef enum {
    QUICK_ACT_PLAYER = 0,
    QUICK_ACT_QUEUE,
    QUICK_ACT_SEARCH,
    QUICK_ACT_ALBUM,
    QUICK_ACT_ARTIST,
    QUICK_ACT_FAVS,
    QUICK_ACT_SETTINGS,
    QUICK_ACT_CLOSE,
} quick_action_t;

static quick_action_t quick_slot_action(const sonix_app_t *app, int idx, const char **title_out)
{
    static const quick_action_t normal_map[QUICK_ITEMS] = {
        QUICK_ACT_PLAYER, QUICK_ACT_QUEUE, QUICK_ACT_SEARCH, QUICK_ACT_ALBUM,
        QUICK_ACT_ARTIST, QUICK_ACT_FAVS, QUICK_ACT_SETTINGS, QUICK_ACT_CLOSE
    };
    static const quick_action_t search_map[QUICK_ITEMS] = {
        QUICK_ACT_SEARCH, QUICK_ACT_PLAYER, QUICK_ACT_QUEUE, QUICK_ACT_ALBUM,
        QUICK_ACT_ARTIST, QUICK_ACT_FAVS, QUICK_ACT_SETTINGS, QUICK_ACT_CLOSE
    };
    static const char *const titles[8] = {
        "正在播放", "播放队列", "搜索歌曲", "当前专辑",
        "当前艺人", "收藏歌曲", "系统设置", "关闭菜单"
    };
    bool in_search_page = (app->page == PAGE_SEARCH);
    bool in_search_list = (app->page == PAGE_LIST && app->list_mode == LIST_SEARCH);
    bool prioritize_search = in_search_page || in_search_list;
    quick_action_t act = (idx >= 0 && idx < QUICK_ITEMS)
                             ? (prioritize_search ? search_map[idx] : normal_map[idx])
                             : QUICK_ACT_CLOSE;
    if (title_out) {
        if (act == QUICK_ACT_SEARCH && prioritize_search)
            *title_out = in_search_page ? "搜索操作" : "呼出搜索键盘";
        else
            *title_out = titles[act];
    }
    return act;
}

void open_quick_menu(sonix_app_t *app)
{
    if (!app->popup_overlay || app->popup_kind != MENU_NONE)
        return;
    lv_label_set_text(app->popup_title, "快捷菜单");
    for (int i = 0; i < QUICK_ITEMS; ++i) {
        const char *title = "";
        quick_slot_action(app, i, &title);
        if (app->popup_labels[i])
            lv_label_set_text(app->popup_labels[i], title);
    }
    popup_open(app, MENU_QUICK, QUICK_ITEMS, 0u);
}

static void quick_item_action(sonix_app_t *app, size_t idx)
{
    quick_action_t act = quick_slot_action(app, (int)idx, NULL);
    bool from_player = app->page == PAGE_PLAYER;
    if (act == QUICK_ACT_PLAYER) {
        if (from_player) {
            popup_close(app, true);
        } else {
            popup_close(app, false);
            open_player_cb(NULL);
            if (app->page == PAGE_PLAYER) {
                nav_stack_clear(app);
                app->player_return = PAGE_HOME;
                app->quick_return_player = false;
            } else {
                populate_page_nav(app, app->page);
            }
        }
    } else if (act == QUICK_ACT_QUEUE) {
        popup_close(app, false);
        nav_stack_clear(app);
        app->quick_return_player = from_player;
        open_active_queue(app);
    } else if (act == QUICK_ACT_SEARCH) {
        popup_close(app, false);
        if (app->page == PAGE_SEARCH) {
            open_search_menu(app);
        } else if (app->page == PAGE_LIST && app->list_mode == LIST_SEARCH) {
            reopen_search_keyboard(app);
        } else {
            nav_stack_clear(app);
            app->quick_return_player = from_player;
            open_search_cb(NULL);
        }
    } else if (act == QUICK_ACT_ALBUM || act == QUICK_ACT_ARTIST) {
        music_group_kind_t kind = act == QUICK_ACT_ALBUM
                                      ? MUSIC_GROUP_ALBUM : MUSIC_GROUP_ARTIST;
        if (open_current_group(app, kind)) {
            nav_stack_clear(app);
            app->quick_return_player = from_player;
        } else {
            popup_close(app, true);
        }
    } else if (act == QUICK_ACT_FAVS) {
        popup_close(app, false);
        nav_stack_clear(app);
        app->quick_return_player = from_player;
        open_favs(app);
    } else if (act == QUICK_ACT_SETTINGS) {
        popup_close(app, false);
        nav_stack_clear(app);
        app->quick_return_player = false;
        open_settings(app);
    } else {
        popup_close(app, true);
    }
}

static void popup_item_cb(lv_event_t *event)
{
    sonix_app_t *app = current_app;
    size_t idx = (size_t)(uintptr_t)lv_event_get_user_data(event);
    if (app->popup_kind == MENU_NONE || idx >= app->popup_count)
        return;
    switch (app->popup_kind) {
    case MENU_MORE: more_item_action(app, idx); break;
    case MENU_PLAY_TOOLS: play_tools_action(app, idx); break;
    case MENU_QUICK: quick_item_action(app, idx); break;
    case MENU_CONTEXT: context_item_action(app, idx); break;
    case MENU_SEARCH: search_menu_action(app, idx); break;
    default: break;
    }
}

void popup_menu_ui(sonix_app_t *app)
{
    app->popup_overlay = box(lv_layer_top(), sx(app, 40), sy(app, 120),
                             sx(app, 280), sy(app, 320), sx(app, 10), 0x26282c);
    lv_obj_set_height(app->popup_overlay, LV_SIZE_CONTENT);
    lv_obj_set_style_max_height(app->popup_overlay, sy(app, 560), 0);
    lv_obj_set_style_border_width(app->popup_overlay, 1, 0);
    lv_obj_set_style_border_color(app->popup_overlay, lv_color_hex(0x3e424a), 0);
    lv_obj_set_flex_flow(app->popup_overlay, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(app->popup_overlay, LV_FLEX_ALIGN_START,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_hor(app->popup_overlay, sx(app, 12), 0);
    lv_obj_set_style_pad_ver(app->popup_overlay, sy(app, 10), 0);
    lv_obj_set_style_pad_row(app->popup_overlay, sy(app, 5), 0);

    app->popup_thumb_box = box(app->popup_overlay, 0, 0,
                               sx(app, 216), sy(app, 216), sx(app, 8), 0x1a1c20);
    lv_obj_set_style_clip_corner(app->popup_thumb_box, true, 0);
    app->popup_thumb_icon = label(app->popup_thumb_box, app->font_large, 0x7b8594,
                                  0, sy(app, 92), sx(app, 216), sy(app, 32), "♪");
    lv_obj_set_style_text_align(app->popup_thumb_icon, LV_TEXT_ALIGN_CENTER, 0);
    app->popup_thumb_img = lv_image_create(app->popup_thumb_box);
    lv_obj_set_pos(app->popup_thumb_img, 0, 0);
    lv_obj_set_size(app->popup_thumb_img, sx(app, 216), sy(app, 216));
    lv_obj_add_flag(app->popup_thumb_img, LV_OBJ_FLAG_HIDDEN);

    app->popup_title = lv_label_create(app->popup_overlay);
    lv_obj_set_width(app->popup_title, sx(app, 256));
    lv_obj_set_height(app->popup_title, LV_SIZE_CONTENT);
    lv_obj_set_style_text_font(app->popup_title, app->font_body, 0);
    lv_obj_set_style_text_color(app->popup_title, lv_color_hex(0xffffff), 0);
    lv_label_set_long_mode(app->popup_title, LV_LABEL_LONG_SCROLL_CIRCULAR);
    lv_label_set_text(app->popup_title, "");

    /* Circular mode can scroll vertically if the font line box is taller
     * than the label, even when the text fits perfectly across the row. */
    const lv_font_t *info_font = app->font_mini ? app->font_mini : LV_FONT_DEFAULT;
    int32_t info_height = lv_font_get_line_height(info_font);
    app->popup_info_sub = lv_label_create(app->popup_overlay);
    lv_obj_set_width(app->popup_info_sub, sx(app, 256));
    lv_obj_set_height(app->popup_info_sub, info_height);
    lv_obj_set_style_text_font(app->popup_info_sub, info_font, 0);
    lv_obj_set_style_text_color(app->popup_info_sub, lv_color_hex(0xb6beca), 0);
    lv_obj_set_style_text_align(app->popup_info_sub, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(app->popup_info_sub, LV_LABEL_LONG_CLIP);

    app->popup_info_meta = lv_label_create(app->popup_overlay);
    lv_obj_set_width(app->popup_info_meta, sx(app, 256));
    lv_obj_set_height(app->popup_info_meta, info_height);
    lv_obj_set_style_text_font(app->popup_info_meta, info_font, 0);
    lv_obj_set_style_text_color(app->popup_info_meta, lv_color_hex(0x8c96a6), 0);
    lv_obj_set_style_text_align(app->popup_info_meta, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(app->popup_info_meta, LV_LABEL_LONG_CLIP);

    app->popup_divider = box(app->popup_overlay, 0, 0, sx(app, 256), 1, 0, 0x353942);

    for (size_t i = 0; i < POPUP_MAX_ITEMS; ++i) {
        app->popup_btns[i] = box(app->popup_overlay, 0, 0, sx(app, 256),
                                 sy(app, 36), sx(app, 6), 0x30343a);
        lv_obj_set_style_bg_color(app->popup_btns[i], lv_color_hex(0x3584e4),
                                  LV_STATE_FOCUSED);
        lv_obj_set_style_outline_width(app->popup_btns[i], 0, LV_STATE_FOCUSED);
        app->popup_labels[i] = label(app->popup_btns[i], app->font_body,
                                     0xffffff, sx(app, 12), sy(app, 4),
                                     sx(app, 232), sy(app, 28), "");
        lv_obj_add_event_cb(app->popup_btns[i], popup_item_cb,
                            LV_EVENT_CLICKED, (void *)(uintptr_t)i);
    }
    lv_obj_add_flag(app->popup_overlay, LV_OBJ_FLAG_HIDDEN);
}

static const char *scan_stage_name(lib_scan_stage_t st)
{
    switch (st) {
    case LIB_STAGE_SCAN_DIR: return "阶段 1/4: 扫描音乐目录";
    case LIB_STAGE_INDEX_TAGS: return "阶段 2/4: 解析标签与搜索索引";
    case LIB_STAGE_COMMIT_DB: return "阶段 3/4: 写入曲库缓存";
    case LIB_STAGE_DONE: return "阶段 4/4: 扫描完成";
    default: return "准备扫描...";
    }
}

void update_scan_modal(sonix_app_t *app)
{
    if (!app->scan_overlay)
        return;
    unsigned seq = atomic_load(&app->library.scan_seq);
    lib_scan_stage_t st = LIB_STAGE_IDLE;
    unsigned done = 0, total = 0;
    char msg[88] = {0};
    music_library_copy_progress(&app->library, &st, &done, &total, msg, sizeof(msg));

    bool active = atomic_load(&app->library.scanning) || atomic_load(&app->library.indexing);
    if (seq == app->shown_scan_seq && app->scan_modal_open &&
        (st != LIB_STAGE_DONE || active))
        return;
    app->shown_scan_seq = seq;

    lv_label_set_text(app->scan_stage_lbl, scan_stage_name(st));
    unsigned pct = 0;
    if (st == LIB_STAGE_SCAN_DIR) {
        pct = done ? (5u + (done % 20u)) : 5u;
        lv_label_set_text_fmt(app->scan_count_lbl, "已发现 %u 首音频文件", done);
    } else if (st == LIB_STAGE_INDEX_TAGS) {
        pct = total ? (25u + (done * 65u) / total) : 50u;
        lv_label_set_text_fmt(app->scan_count_lbl, "%u / %u 首 (%u%%)", done, total, pct);
    } else if (st == LIB_STAGE_COMMIT_DB) {
        pct = 94u;
        lv_label_set_text_fmt(app->scan_count_lbl, "原子写入缓存 (%u 首)", total);
    } else if (st == LIB_STAGE_DONE) {
        pct = 100u;
        lv_label_set_text_fmt(app->scan_count_lbl, "完成 · 共 %u 首 (100%%)", total);
    } else {
        lv_label_set_text(app->scan_count_lbl, "初始化...");
    }
    lv_bar_set_value(app->scan_bar, (int)pct, LV_ANIM_OFF);

    if (msg[0] && strcmp(msg, app->scan_log_lines[3]) != 0) {
        for (int i = 0; i < 3; ++i)
            snprintf(app->scan_log_lines[i], sizeof(app->scan_log_lines[i]),
                     "%s", app->scan_log_lines[i + 1]);
        snprintf(app->scan_log_lines[3], sizeof(app->scan_log_lines[3]), "%s", msg);
    }
    char joined[400];
    int pos = 0;
    for (int i = 0; i < 4; ++i) {
        if (!app->scan_log_lines[i][0])
            continue;
        pos += snprintf(joined + pos, sizeof(joined) - (size_t)pos, "%s%s",
                        pos > 0 ? "\n" : "", app->scan_log_lines[i]);
        if (pos >= (int)sizeof(joined))
            break;
    }
    lv_label_set_text(app->scan_log_lbl, pos > 0 ? joined : "等待扫描信息...");

    if (app->scan_btn_lbl)
        lv_label_set_text(app->scan_btn_lbl,
                          (!active && st == LIB_STAGE_DONE) ? "完成" : "取消");

    if (app->scan_blocking && !active && st == LIB_STAGE_DONE) {
        app->scan_blocking = false;
        if (app->exit_open && app->exit_is_scan_cancel)
            close_exit_menu(app);
        close_scan_modal(app);
        notify("首次建库扫描完成");
    }
    if (app->page == PAGE_LIST && app->list_mode == LIST_SETTINGS)
        update_settings(app);
}

void open_scan_modal(sonix_app_t *app, bool startup_initial)
{
    if (!app->scan_overlay)
        return;
    cursor_cancel(app);
    app->scan_modal_startup = startup_initial;
    app->scan_blocking = startup_initial;
    app->scan_modal_open = true;
    lv_label_set_text(app->scan_title_lbl,
                      startup_initial ? "首次建库扫描" : "重新扫描曲库");
    update_scan_modal(app);
    lv_obj_remove_flag(app->scan_overlay, LV_OBJ_FLAG_HIDDEN);
    lv_obj_update_layout(app->scan_overlay);
    lv_obj_center(app->scan_overlay);
    lv_obj_move_foreground(app->scan_overlay);
    epass_nav_begin_page(&app->nav);
    epass_nav_add(&app->nav, app->scan_btn);
    lv_group_focus_obj(app->scan_btn);
}

void close_scan_modal(sonix_app_t *app)
{
    if (!app->scan_modal_open)
        return;
    app->scan_modal_open = false;
    app->scan_blocking = false;
    if (app->scan_overlay)
        lv_obj_add_flag(app->scan_overlay, LV_OBJ_FLAG_HIDDEN);
    populate_page_nav(app, app->page);
    if (app->page == PAGE_LIST)
        set_list_focus(app, app->list_focus_row);
}

static void scan_btn_cb(lv_event_t *event)
{
    (void)event;
    sonix_app_t *app = current_app;
    bool active = atomic_load(&app->library.scanning) || atomic_load(&app->library.indexing);
    lib_scan_stage_t st = (lib_scan_stage_t)atomic_load(&app->library.scan_stage);
    if (!active && st == LIB_STAGE_DONE) {
        app->scan_blocking = false;
        close_scan_modal(app);
    } else {
        open_exit_confirm(app, true);
    }
}

void scan_modal_ui(sonix_app_t *app)
{
    app->scan_overlay = box(lv_layer_top(), sx(app, 24), sy(app, 150),
                            sx(app, 312), sy(app, 300), sx(app, 12), 0x242831);
    lv_obj_set_height(app->scan_overlay, LV_SIZE_CONTENT);
    lv_obj_set_style_border_width(app->scan_overlay, 1, 0);
    lv_obj_set_style_border_color(app->scan_overlay, lv_color_hex(0x5e89bb), 0);
    lv_obj_set_flex_flow(app->scan_overlay, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(app->scan_overlay, LV_FLEX_ALIGN_START,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_hor(app->scan_overlay, sx(app, 14), 0);
    lv_obj_set_style_pad_ver(app->scan_overlay, sy(app, 14), 0);
    lv_obj_set_style_pad_row(app->scan_overlay, sy(app, 8), 0);

    app->scan_title_lbl = lv_label_create(app->scan_overlay);
    lv_obj_set_width(app->scan_title_lbl, sx(app, 284));
    lv_obj_set_height(app->scan_title_lbl, LV_SIZE_CONTENT);
    lv_obj_set_style_text_font(app->scan_title_lbl, app->font_body, 0);
    lv_obj_set_style_text_color(app->scan_title_lbl, lv_color_hex(0xffffff), 0);
    lv_label_set_text(app->scan_title_lbl, "重新扫描曲库");

    app->scan_stage_lbl = lv_label_create(app->scan_overlay);
    lv_obj_set_width(app->scan_stage_lbl, sx(app, 284));
    lv_obj_set_height(app->scan_stage_lbl, LV_SIZE_CONTENT);
    lv_obj_set_style_text_font(app->scan_stage_lbl, app->font_small, 0);
    lv_obj_set_style_text_color(app->scan_stage_lbl, lv_color_hex(0x9bc8ff), 0);

    app->scan_bar = lv_bar_create(app->scan_overlay);
    lv_obj_set_size(app->scan_bar, sx(app, 284), sy(app, 10));
    lv_bar_set_range(app->scan_bar, 0, 100);
    lv_obj_set_style_bg_color(app->scan_bar, lv_color_hex(0x34404b), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(app->scan_bar, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(app->scan_bar, lv_color_hex(0x3584e4), LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(app->scan_bar, LV_OPA_COVER, LV_PART_INDICATOR);

    app->scan_count_lbl = lv_label_create(app->scan_overlay);
    lv_obj_set_width(app->scan_count_lbl, sx(app, 284));
    lv_obj_set_height(app->scan_count_lbl, LV_SIZE_CONTENT);
    lv_obj_set_style_text_font(app->scan_count_lbl, app->font_mini, 0);
    lv_obj_set_style_text_color(app->scan_count_lbl, lv_color_hex(0xd0d8e4), 0);

    lv_obj_t *log_box = box(app->scan_overlay, 0, 0, sx(app, 284), sy(app, 82),
                            sx(app, 6), 0x161a22);
    lv_obj_set_style_border_width(log_box, 1, 0);
    lv_obj_set_style_border_color(log_box, lv_color_hex(0x344052), 0);
    app->scan_log_lbl = label(log_box, app->font_mini, 0x9ea8b8,
                              sx(app, 8), sy(app, 6), sx(app, 268), sy(app, 70), "");
    lv_obj_set_style_text_line_space(app->scan_log_lbl, sy(app, 2), 0);
    lv_label_set_long_mode(app->scan_log_lbl, LV_LABEL_LONG_CLIP);

    app->scan_btn = box(app->scan_overlay, 0, 0, sx(app, 284), sy(app, 36),
                        sx(app, 6), 0x30343a);
    lv_obj_set_style_bg_color(app->scan_btn, lv_color_hex(0x3584e4), LV_STATE_FOCUSED);
    lv_obj_set_style_outline_width(app->scan_btn, 0, LV_STATE_FOCUSED);
    app->scan_btn_lbl = label(app->scan_btn, app->font_body, 0xffffff,
                              0, sy(app, 4), sx(app, 284), sy(app, 28), "取消");
    lv_obj_set_style_text_align(app->scan_btn_lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_add_event_cb(app->scan_btn, scan_btn_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_flag(app->scan_overlay, LV_OBJ_FLAG_HIDDEN);
}

static void close_exit_menu(sonix_app_t *app)
{
    if (!app->exit_open)
        return;
    cursor_cancel(app);
    app->exit_open = false;
    app->exit_is_scan_cancel = false;
    if (app->exit_overlay)
        lv_obj_add_flag(app->exit_overlay, LV_OBJ_FLAG_HIDDEN);
    if (app->scan_modal_open && app->scan_btn) {
        epass_nav_begin_page(&app->nav);
        epass_nav_add(&app->nav, app->scan_btn);
        lv_group_focus_obj(app->scan_btn);
    } else {
        populate_page_nav(app, app->page);
    }
}

static void open_exit_confirm(sonix_app_t *app, bool is_scan_cancel)
{
    if (!app->exit_overlay || app->exit_open)
        return;
    cursor_cancel(app);
    epass_adjust_cancel(&app->details_adjust);
    epass_adjust_cancel(&app->editor.hold);
    app->exit_open = true;
    app->exit_is_scan_cancel = is_scan_cancel;
    if (is_scan_cancel) {
        lv_label_set_text(app->exit_title_lbl,
                          app->scan_blocking ? "中止初始化？" : "取消扫描？");
        lv_label_set_text(app->exit_sub_lbl,
                          app->scan_blocking ? "未完成建库将清理缓存并退出" : "将清理临时缓存并保留原曲库");
        lv_label_set_text(app->exit_btn_labels[0], "继续扫描");
        lv_label_set_text(app->exit_btn_labels[1],
                          app->scan_blocking ? "确认退出" : "确认取消");
    } else {
        lv_label_set_text(app->exit_title_lbl, "退出播放器？");
        lv_label_set_text(app->exit_sub_lbl, "确认后将停止播放并保存进度");
        lv_label_set_text(app->exit_btn_labels[0], "取消");
        lv_label_set_text(app->exit_btn_labels[1], "确认退出");
    }
    lv_obj_remove_flag(app->exit_overlay, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(app->exit_overlay);
    epass_nav_begin_page(&app->nav);
    for (int i = 0; i < 2; ++i)
        epass_nav_add(&app->nav, app->exit_btns[i]);
    lv_group_focus_obj(app->exit_btns[0]);
}

static void exit_item_cb(lv_event_t *event)
{
    sonix_app_t *app = current_app;
    if (!app->exit_open)
        return;
    lv_obj_t *target = lv_event_get_target(event);
    if (target == app->exit_btns[1]) {
        bool scan_cancel = app->exit_is_scan_cancel;
        bool exit_after_cancel = scan_cancel && app->scan_blocking;
        cursor_cancel(app);
        app->exit_open = false;
        app->exit_is_scan_cancel = false;
        if (app->exit_overlay)
            lv_obj_add_flag(app->exit_overlay, LV_OBJ_FLAG_HIDDEN);
        if (scan_cancel) {
            music_library_cancel_async(&app->library);
            if (exit_after_cancel) {
                app->scan_blocking = false;
                app->scan_modal_open = false;
                if (app->scan_overlay)
                    lv_obj_add_flag(app->scan_overlay, LV_OBJ_FLAG_HIDDEN);
                app->exit_requested = true;
            } else {
                close_scan_modal(app);
                notify("已取消扫描，保留原有曲库");
            }
        } else {
            app->exit_requested = true;
        }
    } else {
        close_exit_menu(app);
    }
}

void exit_ui(sonix_app_t *app)
{
    static const char *const titles[2] = { "取消", "确认退出" };
    app->exit_overlay = box(lv_layer_top(), sx(app, 52), sy(app, 236),
                            sx(app, 256), sy(app, 148), sx(app, 10), 0x26282c);
    lv_obj_set_style_border_width(app->exit_overlay, 1, 0);
    lv_obj_set_style_border_color(app->exit_overlay, lv_color_hex(0x3e424a), 0);

    app->exit_title_lbl = label(app->exit_overlay, app->font_body, 0xffffff,
                                sx(app, 16), sy(app, 16), sx(app, 224), sy(app, 26), "退出播放器？");
    lv_obj_set_style_text_align(app->exit_title_lbl, LV_TEXT_ALIGN_CENTER, 0);

    app->exit_sub_lbl = label(app->exit_overlay, app->font_mini, 0xaeb7c2,
                              sx(app, 12), sy(app, 46), sx(app, 232), sy(app, 22), "确认后将停止播放并保存进度");
    lv_obj_set_style_text_align(app->exit_sub_lbl, LV_TEXT_ALIGN_CENTER, 0);

    for (int i = 0; i < 2; ++i) {
        app->exit_btns[i] = box(app->exit_overlay, sx(app, i == 0 ? 16 : 136), sy(app, 86),
                                sx(app, 104), sy(app, 42), sx(app, 8), 0x343840);
        lv_obj_set_style_bg_color(app->exit_btns[i],
                                  lv_color_hex(i == 0 ? 0x3584e4 : 0xc0392b),
                                  LV_STATE_FOCUSED);
        lv_obj_set_style_outline_width(app->exit_btns[i], 0, LV_STATE_FOCUSED);
        app->exit_btn_labels[i] = label(app->exit_btns[i], app->font_body, 0xffffff,
                                        sx(app, 4), sy(app, 8), sx(app, 96), sy(app, 26), titles[i]);
        lv_obj_set_style_text_align(app->exit_btn_labels[i], LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_add_event_cb(app->exit_btns[i], exit_item_cb, LV_EVENT_CLICKED, NULL);
    }
    lv_obj_add_flag(app->exit_overlay, LV_OBJ_FLAG_HIDDEN);
}

static void append_track_ext(char *title, size_t cap, const char *path)
{
    const char *base = music_basename(path);
    const char *dot = strrchr(base, '.');
    if (!dot || !dot[1])
        return;
    size_t tlen = strlen(title);
    size_t elen = strlen(dot);
    if (tlen >= elen && strcasecmp(title + tlen - elen, dot) == 0)
        return;
    if (tlen + elen < cap)
        memcpy(title + tlen, dot, elen + 1);
}

static void populate_track_row(sonix_app_t *app, unsigned row, size_t track_index,
                               const char *fallback_name,
                               char *title_out, size_t title_sz)
{
    char path[1024];
    sonix_tags_t tags = {0};
    if (track_index == SIZE_MAX ||
        !music_library_copy_track(&app->library, track_index, path, sizeof(path), &tags)) {
        if (fallback_name) {
            char ext[16];
            music_display_title(fallback_name, NULL, title_out, title_sz);
            append_track_ext(title_out, title_sz, fallback_name);
            format_ext_upper(fallback_name, ext, sizeof(ext));
            snprintf(app->list_sub_cache[row], sizeof(app->list_sub_cache[row]),
                     "%s", "本地音频");
            snprintf(app->list_meta_cache[row], sizeof(app->list_meta_cache[row]),
                     "%s", ext);
        }
        return;
    }
    music_display_title(path, &tags, title_out, title_sz);
    append_track_ext(title_out, title_sz, path);
    const char *art = sonix_tags_display_artist(&tags);
    if (tags.album[0])
        snprintf(app->list_sub_cache[row], sizeof(app->list_sub_cache[row]),
                 "%s · %s", art[0] ? art : "未知艺人", tags.album);
    else
        snprintf(app->list_sub_cache[row], sizeof(app->list_sub_cache[row]),
                 "%s", art[0] ? art : "未知艺人");
    char ext[16];
    format_ext_upper(path, ext, sizeof(ext));
    char meta[128];
    size_t moff = (size_t)snprintf(meta, sizeof(meta), "%s", ext);
    if (tags.year > 0 && moff < sizeof(meta))
        moff += (size_t)snprintf(meta + moff, sizeof(meta) - moff, " · %u", tags.year);
    if (tags.genre[0] && moff < sizeof(meta))
        moff += (size_t)snprintf(meta + moff, sizeof(meta) - moff, " · %s", tags.genre);
    if (tags.has_rg && moff < sizeof(meta))
        (void)snprintf(meta + moff, sizeof(meta) - moff, " · RG %.1fdB", tags.rg_gain_db);
    snprintf(app->list_meta_cache[row], sizeof(app->list_meta_cache[row]), "%s", meta);
    if (app->list_mode == LIST_MOST_PLAYED) {
        unsigned cnt = sonix_state_get_playcount(&app->state_cfg, path);
        snprintf(app->list_badge_cache[row], sizeof(app->list_badge_cache[row]),
                 "已播放 %u 次", cnt);
        app->list_badge_color[row] = 0x9bc8ff;
    } else if (sonix_state_is_fav(&app->state_cfg, path)) {
        snprintf(app->list_badge_cache[row], sizeof(app->list_badge_cache[row]),
                 "已收藏");
        app->list_badge_color[row] = 0xe0b858;
    }
}

void update_list(sonix_app_t *app)
{
    const char *heading = "全部歌曲";
    size_t count = app->items.count;
    bool categories = app->list_mode == LIST_CATEGORIES;
    bool guide = app->list_mode == LIST_GUIDE;
    bool compact = categories || guide;
    lv_obj_set_flag(app->list_info_panel, LV_OBJ_FLAG_HIDDEN, compact);
    if (categories) {
        heading = "分类";
        count = CATEGORY_TILES;
    } else if (guide) {
        heading = "操作指引";
        count = guide_topic_count();
    } else if (app->list_mode == LIST_SETTINGS) {
        heading = "设置";
        count = SETTINGS_ITEMS;
        lv_label_set_text_fmt(app->list_status, "共 %zu 项", count);
    } else if (app->list_mode == LIST_BROWSER) {
        heading = app->browser_dir ? music_basename(app->browser_dir) : "文件浏览";
        count = app->browser.count;
        lv_label_set_text_fmt(app->list_status, "共 %zu 项", count);
    } else if (app->list_mode == LIST_GROUPS) {
        heading = app->group_title;
        count = app->groups.count;
        lv_label_set_text_fmt(app->list_status, "共 %zu 项", count);
    } else {
        if (app->list_mode == LIST_GROUP_TRACKS)
            heading = app->group_title;
        else if (app->list_mode == LIST_FAVS)
            heading = "收藏";
        else if (app->list_mode == LIST_MOST_PLAYED)
            heading = "常听";
        else if (app->list_mode == LIST_QUEUE)
            heading = "播放队列";
        else if (app->list_mode == LIST_SEARCH)
            heading = "搜索结果";

        if (count) {
            if (app->list_mode == LIST_ALL && app->library.truncated)
                lv_label_set_text_fmt(app->list_status, "%zu 首(上限)", count);
            else
                lv_label_set_text_fmt(app->list_status, "共 %zu 首", count);
        } else {
            const char *empty_msg =
                app->list_mode == LIST_FAVS        ? "暂无收藏" :
                app->list_mode == LIST_MOST_PLAYED ? "暂无记录" :
                app->list_mode == LIST_QUEUE       ? "当前无队列" :
                app->list_mode == LIST_SEARCH ||
                app->list_mode == LIST_GROUP_TRACKS ? "共 0 首" : "没有歌曲";
            lv_label_set_text(app->list_status, empty_msg);
        }
    }
    lv_label_set_text(app->list_heading, heading);
    if (app->list_offset >= count)
        app->list_offset = count ? ((count - 1) / LIST_ROWS) * LIST_ROWS : 0;

    bool show_values = (app->list_mode == LIST_SETTINGS);
    for (unsigned row = 0; row < LIST_ROWS; ++row) {
        lv_obj_set_y(app->list_rows[row],
                     sy(app, (compact ? 54 : 122) + (int)row * (compact ? 43 : 42)));
        size_t index = app->list_offset + row;
        bool visible = index < count;
        lv_obj_set_flag(app->list_rows[row], LV_OBJ_FLAG_HIDDEN, !visible);
        app->list_sub_cache[row][0] = '\0';
        app->list_meta_cache[row][0] = '\0';
        app->list_badge_cache[row][0] = '\0';
        app->list_val_cache[row][0] = '\0';
        app->list_idx_cache[row][0] = '\0';
        app->list_badge_color[row] = 0xb8b8b8;
        bool is_settings_action = show_values && visible && index >= 8u;
        lv_obj_set_style_bg_color(app->list_rows[row], lv_color_hex(0x202020), 0);
        lv_obj_set_style_bg_color(app->list_rows[row], lv_color_hex(0x292929),
                                  LV_STATE_FOCUSED);
        lv_obj_set_style_border_width(app->list_rows[row], 0, 0);
        if (app->list_values[row]) {
            lv_obj_set_flag(app->list_values[row], LV_OBJ_FLAG_HIDDEN, !(visible && show_values));
            lv_obj_set_style_text_color(app->list_values[row], lv_color_hex(0x9bc8ff), 0);
        }
        lv_obj_set_width(app->list_names[row],
                         sx(app, !show_values ? 312 : (is_settings_action ? 236 : 172)));
        if (!visible)
            continue;
        if (!compact && !show_values)
            snprintf(app->list_idx_cache[row], sizeof(app->list_idx_cache[row]), "#%02zu", index + 1u);
        char title[128] = {0};
        if (app->list_mode == LIST_CATEGORIES) {
            snprintf(title, sizeof(title), "%s", group_kind_title((music_group_kind_t)index));
        } else if (guide) {
            snprintf(title, sizeof(title), "%s", guide_topic_title(index));
        } else if (app->list_mode == LIST_SETTINGS) {
            char val[40], desc[128];
            setting_item_display(app, index, title, sizeof(title), val, sizeof(val),
                                 desc, sizeof(desc));
            snprintf(app->list_sub_cache[row], sizeof(app->list_sub_cache[row]), "%s", title);
            snprintf(app->list_meta_cache[row], sizeof(app->list_meta_cache[row]), "%s", desc);
            snprintf(app->list_val_cache[row], sizeof(app->list_val_cache[row]), "%s", val);
            if (app->list_values[row])
                lv_label_set_text(app->list_values[row], val);
        } else if (app->list_mode == LIST_GROUPS) {
            snprintf(title, sizeof(title), "%s", app->groups.entries[index].name);
            snprintf(app->list_sub_cache[row], sizeof(app->list_sub_cache[row]),
                     "%s", app->groups.entries[index].name);
            snprintf(app->list_meta_cache[row], sizeof(app->list_meta_cache[row]),
                     "共 %zu 首歌曲", app->groups.entries[index].track_count);
            snprintf(app->list_badge_cache[row], sizeof(app->list_badge_cache[row]),
                     "%s", group_kind_title(app->group_kind));
            app->list_badge_color[row] = 0x9ea8b8;
        } else if (app->list_mode == LIST_BROWSER) {
            const music_browser_entry_t *entry = &app->browser.entries[index];
            if (entry->is_dir) {
                snprintf(title, sizeof(title), "[目录] %s", entry->name);
                snprintf(app->list_sub_cache[row], sizeof(app->list_sub_cache[row]),
                         "文件夹: %s", entry->name);
                snprintf(app->list_meta_cache[row], sizeof(app->list_meta_cache[row]),
                         "%s", app->browser_dir ? app->browser_dir : "/sd/music");
                snprintf(app->list_badge_cache[row], sizeof(app->list_badge_cache[row]),
                         "目录");
                app->list_badge_color[row] = 0x9ea8b8;
            } else {
                populate_track_row(app, row, entry->track_index, entry->name,
                                   title, sizeof(title));
            }
        } else {
            populate_track_row(app, row, app->items.indices[index], NULL,
                               title, sizeof(title));
        }
        snprintf(app->list_name_cache[row], sizeof(app->list_name_cache[row]), "%s", title);
        lv_label_set_text(app->list_names[row], title);
    }
    if (count > LIST_ROWS) {
        size_t pages = (count + LIST_ROWS - 1) / LIST_ROWS;
        size_t cur_p = app->list_offset / LIST_ROWS;
        lv_label_set_text_fmt(app->list_page, "%zu / %zu", cur_p + 1, pages);
        int track_h = sy(app, 452);
        int thumb_h = track_h / (int)pages;
        if (thumb_h < sy(app, 28))
            thumb_h = sy(app, 28);
        int span = track_h - thumb_h;
        int thumb_y = sy(app, 124) + (pages > 1 ? (int)((size_t)span * cur_p / (pages - 1)) : 0);
        lv_obj_set_pos(app->list_scroll_thumb, sx(app, 353), thumb_y);
        lv_obj_set_height(app->list_scroll_thumb, thumb_h);
        lv_obj_remove_flag(app->list_scroll_thumb, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_label_set_text(app->list_page, "");
        lv_obj_add_flag(app->list_scroll_thumb, LV_OBJ_FLAG_HIDDEN);
    }
    set_list_focus(app, 0);
}

void populate_page_nav(sonix_app_t *app, page_t page)
{
    epass_nav_begin_page(&app->nav);
    if (page == PAGE_HOME) {
        for (unsigned i = 0; i < HOME_TILES; ++i)
            epass_nav_add(&app->nav, app->home_tiles[i]);
        if (app->home_focus_index < HOME_TILES) {
            lv_group_focus_obj(app->home_tiles[app->home_focus_index]);
            lv_obj_scroll_to_view(app->home_tiles[app->home_focus_index], LV_ANIM_OFF);
        }
    } else if (page == PAGE_LIST) {
        for (unsigned i = 0; i < LIST_ROWS; ++i)
            if (!lv_obj_has_flag(app->list_rows[i], LV_OBJ_FLAG_HIDDEN))
                epass_nav_add(&app->nav, app->list_rows[i]);
    } else if (page == PAGE_SEARCH) {
        for (int i = 0; i < 36; ++i)
            epass_nav_add(&app->nav, app->search_keys[i]);
        epass_nav_add(&app->nav, app->search_bksp_btn);
        epass_nav_add(&app->nav, app->search_clear_btn);
        epass_nav_add(&app->nav, app->search_close_btn);
        epass_nav_add(&app->nav, app->search_scope_btn);
        lv_obj_t *sbtn = app->search_focus_idx < 36u ? app->search_keys[app->search_focus_idx]
                       : app->search_focus_idx == 36u ? app->search_bksp_btn
                       : app->search_focus_idx == 37u ? app->search_clear_btn
                       : app->search_focus_idx == 38u ? app->search_close_btn
                       : app->search_scope_btn;
        lv_group_focus_obj(sbtn);
    } else if (page == PAGE_DETAILS) {
        /* Pure text scroll page: Key 1/2 scroll, Key 4 back */
    } else {
        epass_nav_add(&app->nav, app->player_progress);
        epass_nav_add(&app->nav, app->repeat_btn);
        epass_nav_add(&app->nav, app->prev_btn);
        epass_nav_add(&app->nav, app->play_btn);
        epass_nav_add(&app->nav, app->next_btn);
        epass_nav_add(&app->nav, app->more_btn);
        lv_group_focus_obj(app->play_btn);
    }
}

void show_page(sonix_app_t *app, page_t page)
{
    app->page = page;
    app->popup_kind = MENU_NONE;
    app->popup_count = 0;
    app->popup_prev_focus = NULL;
    app->more_quick = false;
    app->exit_open = false;
    if (page == PAGE_HOME) {
        nav_stack_clear(app);
        app->quick_return_player = false;
    }
    cursor_cancel(app);
    epass_adjust_cancel(&app->details_adjust);
    epass_adjust_cancel(&app->editor.hold);
    if (app->popup_overlay)
        lv_obj_add_flag(app->popup_overlay, LV_OBJ_FLAG_HIDDEN);
    if (app->exit_overlay)
        lv_obj_add_flag(app->exit_overlay, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_flag(app->home, LV_OBJ_FLAG_HIDDEN, page != PAGE_HOME);
    lv_obj_set_flag(app->tracks, LV_OBJ_FLAG_HIDDEN,
                     page != PAGE_LIST && page != PAGE_SEARCH);
    lv_obj_set_flag(app->search_page, LV_OBJ_FLAG_HIDDEN, page != PAGE_SEARCH);
    if (page == PAGE_SEARCH)
        lv_obj_move_foreground(app->search_page);
    lv_obj_set_flag(app->player, LV_OBJ_FLAG_HIDDEN, page != PAGE_PLAYER);
    if (page == PAGE_PLAYER)
        refresh_lyrics_view(app, atomic_load(&app->audio.elapsed_ms),
                            atomic_load(&app->audio.duration));
    lv_obj_set_flag(app->details_page, LV_OBJ_FLAG_HIDDEN, page != PAGE_DETAILS);
    populate_page_nav(app, page);
    if (page == PAGE_LIST)
        set_list_focus(app, app->list_focus_row);
}

void mmss(unsigned sec, char out[16])
{
    snprintf(out, 16, "%02u:%02u", sec / 60, sec % 60);
}

void update_repeat_icon(sonix_app_t *app, play_mode_t mode)
{
    const lv_image_dsc_t *src = &icon_repeat_off;
    uint32_t color = 0x646464;
    switch (mode) {
    case PLAY_MODE_REPEAT_ALL:
        src = &icon_repeat_all;
        color = 0x3584e4;
        break;
    case PLAY_MODE_REPEAT_ONE:
        src = &icon_repeat_one;
        color = 0x3584e4;
        break;
    case PLAY_MODE_SHUFFLE:
        src = &icon_shuffle;
        color = 0x3584e4;
        break;
    case PLAY_MODE_SHUFFLE_REPEAT:
        src = &icon_shuffle_repeat;
        color = 0x3584e4;
        break;
    case PLAY_MODE_NORMAL:
    default:
        src = &icon_repeat_off;
        color = 0x646464;
        break;
    }
    lv_image_set_src(app->player_repeat_icon, src);
    lv_obj_set_style_image_recolor(app->player_repeat_icon, lv_color_hex(color), 0);
    lv_obj_set_style_image_recolor_opa(app->player_repeat_icon, LV_OPA_COVER, 0);
}

static void refresh_tags_and_schedule_cover(sonix_app_t *app, const char *path)
{
    sonix_tags_t tags = {0};
    ssize_t idx = music_library_find_path(&app->library, path);
    if (idx >= 0)
        music_library_copy_track(&app->library, (size_t)idx, NULL, 0, &tags);
    if (!tags.has_tags)
        sonix_tags_read(path, &tags);

    char title[128];
    music_display_title(path, &tags, title, sizeof(title));
    marquee_set_text(app->player_title, title);

    const char *artist = sonix_tags_display_artist(&tags);
    char detail[224];
    if (artist[0] && tags.album[0])
        snprintf(detail, sizeof(detail), "%s · %s", artist, tags.album);
    else if (artist[0])
        snprintf(detail, sizeof(detail), "%s", artist);
    else if (tags.album[0])
        snprintf(detail, sizeof(detail), "%s", tags.album);
    else
        snprintf(detail, sizeof(detail), "未知艺术家");
    marquee_set_text(app->player_detail, detail);

    if (strcmp(path, app->cover_loaded_path) != 0) {
        lv_obj_add_flag(app->player_cover_img, LV_OBJ_FLAG_HIDDEN);
        lv_image_set_src(app->player_cover_img, NULL);
        if (app->player_cover_blur_img) {
            lv_anim_delete(app->player_cover_blur_img, NULL);
            lv_obj_add_flag(app->player_cover_blur_img, LV_OBJ_FLAG_HIDDEN);
            lv_image_set_src(app->player_cover_blur_img, NULL);
        }
        sonix_cover_free(&app->cover);
        sync_player_layers(app);
        if (app->vis_mode != VIS_MODE_OFF && app->vis.pixels) {
            sonix_vis_render(&app->vis, app->vis_mode, NULL, 0, 0);
            lv_image_set_src(app->player_cover_vis_img, &app->vis.dsc);
        }
        app->cover_loaded_path[0] = '\0';
        request_cover_async(app, path, sx(app, 360));
    }
    lyrics_free(&app->lyrics);
    reset_lyric_cache(app);
    lyrics_load(path, title, &app->lyrics);
    refresh_lyrics_view(app, atomic_load(&app->audio.elapsed_ms),
                        atomic_load(&app->audio.duration));
}

static void refresh_state(sonix_app_t *app)
{
    unsigned queue_ver = atomic_load(&app->audio.queue_version);
    if (queue_ver != app->shown_queue_ver && app->page == PAGE_LIST &&
        app->list_mode == LIST_QUEUE && app->popup_kind == MENU_NONE) {
        rebuild_active_queue(app);
        update_list(app);
    }
    unsigned lib_ver = atomic_load(&app->library.version);
    bool indexing_now = atomic_load(&app->library.indexing);
    uint32_t ui_now = now_ms();
    if (lib_ver != app->shown_lib_ver &&
        (!indexing_now || app->shown_lib_ver == UINT_MAX ||
         (uint32_t)(ui_now - app->last_library_ui_ms) >= 250u)) {
        app->shown_lib_ver = lib_ver;
        app->last_library_ui_ms = ui_now;
        bool scanning = atomic_load(&app->library.scanning);
        bool indexing = indexing_now;
        if (scanning)
            lv_label_set_text(app->home_status, "正在扫描曲库...");
        else if (indexing)
            lv_label_set_text_fmt(app->home_status, "%zu 首歌曲（索引标签中）", app->library.count);
        else if (atomic_load(&app->library.db_failed))
            lv_label_set_text_fmt(app->home_status, "索引失败: %.32s",
                                  app->library.db_error);
        else if (atomic_load(&app->library.db_rebuilt))
            lv_label_set_text_fmt(app->home_status, "%zu 首歌曲 · 索引已建立/重建", app->library.count);
        else if (atomic_load(&app->library.db_removed))
            lv_label_set_text_fmt(app->home_status, "%zu 首歌曲 · %u 条旧索引已移除",
                                  app->library.count, atomic_load(&app->library.db_removed));
        else
            lv_label_set_text_fmt(app->home_status, "%zu 首歌曲", app->library.count);
        if (app->page == PAGE_LIST) {
            if (app->list_mode == LIST_SETTINGS) {
                update_settings(app);
            } else if (app->list_mode != LIST_GUIDE) {
                rebuild_current_list(app);
                update_list(app);
            }
        } else if (app->page == PAGE_SEARCH) {
            music_index_list_close(&app->items);
            music_filter_search_scope(&app->library, app->search_query,
                                      app->search_scope, &app->items);
            update_list(app);
            update_search_header(app);
        }
    }

    if (app->cover_mu_ready) {
        sonix_cover_t ready = {0};
        bool swap = false;
        char ready_path[1024] = {0};
        sonix_cover_t ctx_ready = {0};
        bool ctx_swap = false;
        pthread_mutex_lock(&app->cover_mu);
        if (app->cover_ready_has && app->cover_ready_seq == app->cover_req_seq) {
            ready = app->cover_ready;
            app->cover_ready = (sonix_cover_t){0};
            app->cover_ready_has = false;
            snprintf(ready_path, sizeof(ready_path), "%s", app->cover_req_path);
            swap = true;
        }
        if (app->ctx_cover_ready_has && app->ctx_cover_ready_seq == app->ctx_cover_req_seq) {
            ctx_ready = app->ctx_cover_ready;
            app->ctx_cover_ready = (sonix_cover_t){0};
            app->ctx_cover_ready_has = false;
            ctx_swap = true;
        }
        pthread_mutex_unlock(&app->cover_mu);
        if (swap) {
            sonix_cover_free(&app->cover);
            app->cover = ready;
            snprintf(app->cover_loaded_path, sizeof(app->cover_loaded_path), "%s", ready_path);
            lv_image_set_src(app->player_cover_img, &app->cover.dsc);
            sync_player_layers(app);
            if (app->vis_mode != VIS_MODE_OFF && app->vis.pixels) {
                int16_t lr[MUSIC_VIS_FRAMES * MUSIC_CHANNELS];
                unsigned frames = 0, rate = 0;
                if (atomic_load(&app->audio.state) == MUSIC_PLAYING)
                    music_audio_vis_copy(&app->audio, lr, MUSIC_VIS_FRAMES, &frames, &rate);
                update_vis_hud(app, app->vis.hud_fps, app->vis.hud_has_fps);
                sonix_vis_render(&app->vis, app->vis_mode, lr, frames, rate);
                lv_image_set_src(app->player_cover_vis_img, &app->vis.dsc);
            }
        }
        if (ctx_swap) {
            sonix_cover_free(&app->ctx_cover);
            app->ctx_cover = ctx_ready;
            if (app->popup_thumb_img && app->ctx_cover.valid) {
                lv_image_set_src(app->popup_thumb_img, &app->ctx_cover.dsc);
                lv_obj_remove_flag(app->popup_thumb_img, LV_OBJ_FLAG_HIDDEN);
                if (app->popup_thumb_icon)
                    lv_obj_add_flag(app->popup_thumb_icon, LV_OBJ_FLAG_HIDDEN);
            }
        }
    }

    char cur_path[1024];
    bool has_cur = music_audio_current_path(&app->audio, cur_path, sizeof(cur_path));
    if (app->state_cfg.last_track[0] &&
        (app->resume_lib_ver != lib_ver ||
         strcmp(app->resume_checked_path, app->state_cfg.last_track))) {
        app->resume_exists = music_library_find_path(&app->library,
                                             app->state_cfg.last_track) >= 0;
        app->resume_lib_ver = lib_ver;
        snprintf(app->resume_checked_path, sizeof(app->resume_checked_path), "%s",
                 app->state_cfg.last_track);
    }
    bool can_resume = !app->audio.active && !app->resume_handled &&
                      app->state_cfg.last_track[0] && app->resume_exists;
    bool show_mini = (app->audio.active && has_cur) || can_resume;
    if (show_mini) {
        const char *banner_path = has_cur ? cur_path : app->state_cfg.last_track;
        if (strcmp(app->mini_path, banner_path) ||
            app->mini_has_cur != has_cur || app->mini_lib_ver != lib_ver) {
            sonix_tags_t tmp = {0};
            char title[96];
            ssize_t idx = music_library_find_path(&app->library, banner_path);
            if (idx >= 0)
                music_library_copy_track(&app->library, (size_t)idx, NULL, 0, &tmp);
            music_display_title(banner_path, &tmp, title, sizeof(title));
            snprintf(app->mini_label, sizeof(app->mini_label), "%s · %s",
                     has_cur ? "正在播放" : "继续上次", title);
            lv_label_set_text(app->home_mini_label, app->mini_label);
            lv_label_set_text(app->list_mini_label, app->mini_label);
            snprintf(app->mini_path, sizeof(app->mini_path), "%s", banner_path);
            app->mini_has_cur = has_cur;
            app->mini_lib_ver = lib_ver;
        }
    }
    if (show_mini != !lv_obj_has_flag(app->home_mini, LV_OBJ_FLAG_HIDDEN)) {
        lv_obj_set_flag(app->home_mini, LV_OBJ_FLAG_HIDDEN, !show_mini);
        lv_obj_set_flag(app->list_mini, LV_OBJ_FLAG_HIDDEN, !show_mini);
    }

    int mode = atomic_load(&app->audio.play_mode);
    if (mode != app->shown_mode) {
        update_repeat_icon(app, (play_mode_t)mode);
        app->shown_mode = mode;
    }

    unsigned seq = atomic_load(&app->audio.track_seq);
    if (has_cur && (seq != app->shown_track_seq || strcmp(cur_path, app->shown_track_path) != 0)) {
        char fresh_path[1024];
        if (music_audio_current_path(&app->audio, fresh_path, sizeof(fresh_path))) {
            snprintf(cur_path, sizeof(cur_path), "%s", fresh_path);
            seq = atomic_load(&app->audio.track_seq);
        }
        refresh_tags_and_schedule_cover(app, cur_path);
        snprintf(app->shown_track_path, sizeof(app->shown_track_path), "%s", cur_path);
        app->shown_track_seq = seq;
        app->counted_current = false;
        state_commit(app, SONIX_PERSIST_CFG | SONIX_PERSIST_QUEUE);
    }

    unsigned elapsed_ms = atomic_load(&app->audio.elapsed_ms);
    if (has_cur && !app->counted_current && elapsed_ms >= PLAYCOUNT_MIN_MS &&
        atomic_load(&app->audio.state) == MUSIC_PLAYING) {
        sonix_state_inc_playcount(&app->state_cfg, cur_path);
        state_commit(app, SONIX_PERSIST_COUNTS);
        app->counted_current = true;
    }

    uint32_t now = now_ms();
    if (app->page == PAGE_DETAILS && app->details_is_sysinfo &&
        (uint32_t)(now - app->last_sysinfo_ms) >= 500u) {
        app->last_sysinfo_ms = now;
        populate_sysinfo(app);
    }
    if (app->page == PAGE_PLAYER && app->vis_mode != VIS_MODE_OFF &&
        app->vis.pixels &&
        (uint32_t)(now - app->last_vis_ms) >= vis_fps_cap_interval(app->state_cfg.vis_fps_cap)) {
        app->last_vis_ms = now;
        int16_t lr[MUSIC_VIS_FRAMES * MUSIC_CHANNELS];
        unsigned frames = 0, rate = 0;
        if (atomic_load(&app->audio.state) == MUSIC_PLAYING)
            music_audio_vis_copy(&app->audio, lr, MUSIC_VIS_FRAMES, &frames, &rate);
        app->vis_frame_rendered = true;
        app->vis_fps_frames++;
        uint32_t dt = (uint32_t)(now - app->vis_fps_win_ms);
        if (dt >= 1000u) {
            unsigned fps = (app->vis_fps_frames * 1000u + dt / 2u) / dt;
            update_vis_hud(app, fps, true);
            app->vis_fps_frames = 0;
            app->vis_fps_win_ms = now;
        } else {
            update_vis_hud(app, app->vis.hud_fps, app->vis.hud_has_fps);
        }
        sonix_vis_render(&app->vis, app->vis_mode, lr, frames, rate);
        lv_obj_invalidate(app->player_cover_vis_img);
    }

    int state = atomic_load(&app->audio.state);
    if (state != app->shown_state) {
        const char *status_text = "";
        if (app->audio.active) {
            switch (state) {
            case MUSIC_LOADING: status_text = "正在加载"; break;
            case MUSIC_PAUSED: status_text = "已暂停"; break;
            case MUSIC_FINISHED: status_text = "播放完毕"; break;
            case MUSIC_BAD_FILE: status_text = "文件无法解码"; break;
            case MUSIC_NO_CARD: status_text = "未检测到声卡"; break;
            case MUSIC_PCM_ERROR: status_text = "音频输出失败"; break;
            case MUSIC_SWITCHING: status_text = "正在切歌"; break;
            default: status_text = ""; break;
            }
        }
        if (!app->seek_editing)
            lv_label_set_text(app->player_status, status_text);
        lv_image_set_src(app->player_play_icon,
                         state == MUSIC_PLAYING ? &icon_pause : &icon_play);
        app->shown_state = state;
    }

    unsigned elapsed = atomic_load(&app->audio.elapsed);
    unsigned duration = atomic_load(&app->audio.duration);
    if (!app->seek_editing) {
        if (elapsed != app->shown_elapsed || duration != app->shown_duration) {
            char text[16];
            mmss(elapsed, text);
            lv_label_set_text(app->player_time, text);
            if (duration) {
                mmss(duration, text);
                lv_label_set_text(app->player_total, text);
            } else {
                lv_label_set_text(app->player_total, "--:--");
            }
            app->shown_elapsed = elapsed;
            app->shown_duration = duration;
        }
        if (duration != 0 && (elapsed_ms / 100 != app->shown_elapsed_ms / 100 ||
                              app->shown_elapsed_ms == UINT_MAX)) {
            uint64_t duration_ms = (uint64_t)duration * 1000;
            unsigned value = elapsed_ms >= duration_ms ? 1000 :
                             (unsigned)((uint64_t)elapsed_ms * 1000 / duration_ms);
            lv_bar_set_value(app->player_progress, (int32_t)value, LV_ANIM_OFF);
            app->shown_elapsed_ms = elapsed_ms;
        } else if (!duration && app->shown_elapsed_ms != 0) {
            lv_bar_set_value(app->player_progress, 0, LV_ANIM_OFF);
            app->shown_elapsed_ms = 0;
        }
        refresh_lyrics_view(app, elapsed_ms, duration);
    }
}

static void partial_flush(lv_display_t *display, const lv_area_t *area, uint8_t *pixels)
{
    sonix_app_t *app = lv_display_get_user_data(display);
    const hal_buffer_t *fb = &app->platform.buffers[0];
    int32_t w = lv_area_get_width(area);
    int32_t h = lv_area_get_height(area);
    if (area->x1 < 0 || area->y1 < 0 || area->x1 + w > app->platform.width ||
        area->y1 + h > app->platform.height) {
        lv_display_flush_ready(display);
        return;
    }
    if (fb->vaddr && w > 0 && h > 0) {
        uint8_t *dst = (uint8_t *)fb->vaddr + (size_t)area->y1 * fb->pitch +
                       (size_t)area->x1 * 2u;
        const uint8_t *src = pixels;
        for (int32_t y = 0; y < h; ++y) {
            memcpy(dst, src, (size_t)w * 2u);
            dst += fb->pitch;
            src += (size_t)w * 2u;
        }
    }
    lv_display_flush_ready(display);
}

static void setup_display(sonix_app_t *app)
{
    lv_display_t *display = app->platform.display;
    int chunk = app->platform.height / 10;
    size_t size = (size_t)app->platform.width * (size_t)chunk * 2u;
    if (posix_memalign(&app->partial_buf, 32, size) == 0 && app->partial_buf) {
        lv_display_set_user_data(display, app);
        lv_display_set_flush_cb(display, partial_flush);
        lv_display_set_buffers(display, app->partial_buf, NULL, (uint32_t)size,
                               LV_DISPLAY_RENDER_MODE_PARTIAL);
    }
}

size_t list_total_count(const sonix_app_t *app)
{
    if (app->list_mode == LIST_SETTINGS)
        return SETTINGS_ITEMS;
    if (app->list_mode == LIST_CATEGORIES)
        return CATEGORY_TILES;
    if (app->list_mode == LIST_GUIDE)
        return guide_topic_count();
    if (app->list_mode == LIST_BROWSER)
        return app->browser.count;
    if (app->list_mode == LIST_GROUPS)
        return app->groups.count;
    return app->items.count;
}

void key_indicator_actions(sonix_app_t *app, hal_key_t key,
                           const char **short_action,
                           const char **long_action, uint32_t *hold_ms)
{
    *short_action = "按键";
    *long_action = NULL;
    *hold_ms = 0;
    if (app->volume.visible) {
        *short_action = key == HAL_KEY_1 ? "音量减" : key == HAL_KEY_2 ? "音量加" : "关闭音量";
        if (key == HAL_KEY_1 || key == HAL_KEY_2) {
            *long_action = key == HAL_KEY_1 ? "连续音量减" : "连续音量加";
            *hold_ms = EPASS_ADJUST_HOLD_MS;
        }
        return;
    }
    if (app->scan_modal_open) {
        *short_action = (key == HAL_KEY_3 || key == HAL_KEY_4) ? "取消扫描" : "扫描进度";
        return;
    }
    if (app->setting_edit_open) {
        *short_action = key == HAL_KEY_1 ? "减小" :
                        key == HAL_KEY_2 ? "增大" :
                        key == HAL_KEY_3 ? "保存" : "取消";
        if ((key == HAL_KEY_1 || key == HAL_KEY_2) && setting_is_multi(app->setting_edit_id)) {
            *long_action = key == HAL_KEY_1 ? "连续减小" : "连续增大";
            *hold_ms = EPASS_ADJUST_HOLD_MS;
        }
        return;
    }
    if (app->exit_open || app->popup_kind != MENU_NONE) {
        if (key == HAL_KEY_1 || key == HAL_KEY_2) {
            *short_action = app->exit_open ? (key == HAL_KEY_1 ? "左侧选项" : "右侧选项")
                                           : (key == HAL_KEY_1 ? "上一项" : "下一项");
            if (!app->exit_open) {
                *long_action = "连续移动";
                *hold_ms = EPASS_ADJUST_HOLD_MS;
            }
        } else if (key == HAL_KEY_3) {
            *short_action = "确认";
        } else {
            *short_action = app->exit_open ? "取消" : "关闭菜单";
        }
        return;
    }
    if (app->seek_editing) {
        unsigned dur_sec = atomic_load(&app->audio.duration);
        *short_action = dur_sec < 120u ? (key == HAL_KEY_1 ? "快退 2 秒" : key == HAL_KEY_2 ? "快进 2 秒" : "完成调节")
                      : dur_sec <= 600u ? (key == HAL_KEY_1 ? "快退 5 秒" : key == HAL_KEY_2 ? "快进 5 秒" : "完成调节")
                      : (key == HAL_KEY_1 ? "快退 10 秒" : key == HAL_KEY_2 ? "快进 10 秒" : "完成调节");
        if (key == HAL_KEY_1 || key == HAL_KEY_2) {
            *long_action = key == HAL_KEY_1 ? "加速快退" : "加速快进";
            *hold_ms = EPASS_ADJUST_HOLD_MS;
        }
        return;
    }
    if (key == HAL_KEY_1 || key == HAL_KEY_2) {
        if (app->page == PAGE_DETAILS && app->popup_kind == MENU_NONE) {
            *short_action = key == HAL_KEY_1 ? "向上滚动" : "向下滚动";
            *long_action = "加速滚动";
            *hold_ms = EPASS_ADJUST_HOLD_MS;
        } else {
            *short_action = key == HAL_KEY_1 ? "上一项" : "下一项";
            if (app->page == PAGE_PLAYER && !app->seek_editing) {
                *long_action = key == HAL_KEY_1 ? "上一曲" : "下一曲";
                *hold_ms = 450;
            } else if (app->page == PAGE_LIST) {
                *long_action = "快速翻找";
                *hold_ms = EPASS_ADJUST_HOLD_MS;
            } else if (app->page == PAGE_SEARCH || app->page == PAGE_HOME) {
                *long_action = "快速移动";
                *hold_ms = EPASS_ADJUST_HOLD_MS;
            }
        }
        return;
    }
    if (key == HAL_KEY_3) {
        *short_action = app->page == PAGE_PLAYER &&
                        lv_group_get_focused(app->nav.group) == app->player_progress ?
                        "调整进度" : "确认";
        if (app->page == PAGE_PLAYER) {
            *long_action = "更多操作";
            *hold_ms = ENTER_HOLD_MS;
        } else if (app->page == PAGE_SEARCH) {
            *long_action = "搜索操作";
            *hold_ms = ENTER_HOLD_MS;
        } else if (app->page == PAGE_LIST && app->list_mode != LIST_CATEGORIES &&
                   app->list_mode != LIST_SETTINGS && app->list_mode != LIST_GUIDE &&
                   app->nav.group) {
            lv_obj_t *focused = lv_group_get_focused(app->nav.group);
            for (size_t row = 0; row < LIST_ROWS; ++row) {
                if (focused == app->list_rows[row]) {
                    size_t pos = app->list_offset + row;
                    if (is_context_node_row(app, pos)) {
                        *long_action = app->list_mode == LIST_BROWSER ? "目录操作" : "分组操作";
                        *hold_ms = ENTER_HOLD_MS;
                    } else if (pos < list_total_count(app)) {
                        *long_action = "歌曲操作";
                        *hold_ms = ENTER_HOLD_MS;
                    }
                    break;
                }
            }
        }
        return;
    }
    *short_action = "返回";
    *long_action = "调整音量";
    *hold_ms = BACK_HOLD_MS;
}

static void input(sonix_app_t *app)
{
    if (app->seek_editing && (app->page != PAGE_PLAYER || app->popup_kind == MENU_MORE))
        exit_seek_editing(app, true);

    hal_input_event_t event;
    while (hal_input_next_event(&app->platform.input, &event)) {
        const char *short_action, *long_action;
        uint32_t hold_ms;
        key_indicator_actions(app, event.key, &short_action, &long_action, &hold_ms);
        epass_key_indicator_event(&app->key_indicator, &event,
                                  short_action, long_action, hold_ms);
        if (event.key == HAL_KEY_4 && !event.pressed) {
            app->key4_down = false;
            app->key4_stage2_armed = false;
            if (app->key4_quick_fired) {
                app->key4_quick_fired = false;
                continue;
            }
        }
        if (event.key == HAL_KEY_3 && event.pressed)
            app->key4_stage2_armed = false;
        bool volume_was_visible = app->volume.visible;
        if (epass_volume_overlay_handle_event(&app->volume, &event)) {
            if (app->volume_dirty &&
                ((!event.pressed && (event.key == HAL_KEY_1 || event.key == HAL_KEY_2)) ||
                 (volume_was_visible && !app->volume.visible))) {
                state_commit(app, SONIX_PERSIST_CFG);
                app->volume_dirty = false;
            }
            continue;
        }
        if (event.key == HAL_KEY_4 && event.pressed && !event.repeat &&
            !volume_was_visible && !app->scan_modal_open && !app->exit_open &&
            app->popup_kind == MENU_NONE && !app->setting_edit_open && !app->seek_editing) {
            app->key4_down = true;
            app->key4_stage2_armed = true;
            app->key4_quick_fired = false;
            app->key4_down_ms = now_ms();
            epass_key_indicator_set_stage2(&app->key_indicator, "快捷跳转", QUICK_HOLD_MS);
        }
        if (app->setting_edit_open) {
            epass_edit_result_t action = epass_editor_event(&app->editor, &event, now_ms());
            if (action == EPASS_EDIT_CHANGED)
                setting_edit_refresh(app);
            else if (action == EPASS_EDIT_SAVE || action == EPASS_EDIT_CANCEL)
                setting_edit_close(app, action == EPASS_EDIT_SAVE);
            continue;
        }
        if (app->seek_editing) {
            if (event.key == HAL_KEY_1 || event.key == HAL_KEY_2) {
                int dir = (event.key == HAL_KEY_1) ? -1 : 1;
                uint32_t t = now_ms();
                if (event.pressed && !event.repeat)
                    epass_adjust_begin(&app->seek_adjust, dir, t);
                else if (!event.pressed) {
                    bool was_repeated = app->seek_adjust.repeated;
                    epass_adjust_release_t result = epass_adjust_end(&app->seek_adjust, dir, t);
                    if (result == EPASS_ADJUST_SHORT ||
                        (result == EPASS_ADJUST_LONG && !was_repeated))
                        apply_seek_step(app, dir, 0);
                    if (result != EPASS_ADJUST_NONE && app->seek_dirty) {
                        music_audio_seek(&app->audio, app->seek_preview_ms);
                        app->seek_dirty = false;
                    }
                }
                continue;
            }
            if ((event.key == HAL_KEY_3 || event.key == HAL_KEY_4) &&
                event.pressed && !event.repeat) {
                exit_seek_editing(app, true);
                continue;
            }
            continue;
        }
        if (app->page == PAGE_DETAILS && app->popup_kind == MENU_NONE &&
            (event.key == HAL_KEY_1 || event.key == HAL_KEY_2)) {
            int dir = event.key == HAL_KEY_1 ? -1 : 1;
            uint32_t t = now_ms();
            if (event.pressed && !event.repeat) {
                epass_adjust_begin(&app->details_adjust, dir, t);
                lv_obj_scroll_by(app->details_list, 0,
                                 dir < 0 ? sy(app, 72) : -sy(app, 72), LV_ANIM_OFF);
            } else if (!event.pressed) {
                epass_adjust_end(&app->details_adjust, dir, t);
            }
            continue;
        }
        if ((event.key == HAL_KEY_1 || event.key == HAL_KEY_2) &&
            cursor_handle_key(app, &event, now_ms())) {
            continue;
        }
        if (app->scan_modal_open || app->exit_open || app->popup_kind != MENU_NONE) {
            if (event.key == HAL_KEY_4) {
                if (event.pressed && !event.repeat)
                    back(app);
                continue;
            }
            if (event.key == HAL_KEY_3 && event.pressed && !event.repeat && app->nav.long_enter)
                epass_nav_set_long_enter(&app->nav, ENTER_HOLD_MS, NULL, app);
            bool enter_on_press = (app->nav.long_enter == NULL);
            app->user_enter_dispatch = event.key == HAL_KEY_3 &&
                                       (enter_on_press ? (event.pressed && !event.repeat) : !event.pressed);
            epass_nav_handle_hal_event(&app->nav, &event);
            app->user_enter_dispatch = false;
            if (app->exit_requested)
                break;
            continue;
        }
        if (app->page == PAGE_PLAYER && app->popup_kind == MENU_NONE && !app->seek_editing &&
            (event.key == HAL_KEY_1 || event.key == HAL_KEY_2)) {
            int dir = (event.key == HAL_KEY_1) ? -1 : 1;
            uint32_t t = now_ms();
            if (event.pressed && !event.repeat) {
                app->player_skip_dir = dir;
                app->player_skip_start_ms = t;
                app->player_skip_fired = false;
            } else if (event.pressed && event.repeat) {
                if (app->player_skip_dir == dir && !app->player_skip_fired &&
                    (uint32_t)(t - app->player_skip_start_ms) >= 450u) {
                    app->player_skip_fired = true;
                    if (dir < 0)
                        prev_cb(NULL);
                    else
                        next_cb(NULL);
                }
                continue;
            } else if (!event.pressed && app->player_skip_dir == dir) {
                bool fired = app->player_skip_fired;
                app->player_skip_dir = 0;
                app->player_skip_fired = false;
                if (fired)
                    continue;
            }
        } else if (!event.pressed && (event.key == HAL_KEY_1 || event.key == HAL_KEY_2)) {
            app->player_skip_dir = 0;
            app->player_skip_fired = false;
        }
        if (event.key == HAL_KEY_3 && event.pressed && !event.repeat) {
            void (*target_long_enter)(void *) = (long_action && hold_ms) ? long_context : NULL;
            if (app->nav.long_enter != target_long_enter)
                epass_nav_set_long_enter(&app->nav, ENTER_HOLD_MS, target_long_enter, app);
        } else if (event.key == HAL_KEY_4 && event.pressed && !event.repeat) {
            void (*target_long_back)(void *) = (long_action && hold_ms) ? long_back : NULL;
            if (app->nav.long_back != target_long_back)
                epass_nav_set_long_back(&app->nav, BACK_HOLD_MS, target_long_back, app);
        }
        bool enter_on_press = (app->nav.long_enter == NULL);
        app->user_enter_dispatch = event.key == HAL_KEY_3 &&
                                   (enter_on_press ? (event.pressed && !event.repeat) : !event.pressed);
        epass_nav_handle_hal_event(&app->nav, &event);
        app->user_enter_dispatch = false;
    }
    uint32_t cur_ms = now_ms();
    if (app->key4_down && app->key4_stage2_armed && !app->key4_quick_fired &&
        (uint32_t)(cur_ms - app->key4_down_ms) >= QUICK_HOLD_MS) {
        app->key4_quick_fired = true;
        app->key4_stage2_armed = false;
        epass_volume_overlay_hide(&app->volume);
        open_quick_menu(app);
    }
    if (app->player_skip_dir != 0 && !app->player_skip_fired) {
        if ((uint32_t)(cur_ms - app->player_skip_start_ms) >= 450u) {
            app->player_skip_fired = true;
            if (app->player_skip_dir < 0)
                prev_cb(NULL);
            else
                next_cb(NULL);
        }
    }
    uint32_t held;
    if (app->seek_editing && epass_adjust_poll_ex(&app->seek_adjust, cur_ms, 160u, &held))
        apply_seek_step(app, app->seek_adjust.dir, held);
    if (!app->volume.visible && !app->setting_edit_open && !app->seek_editing)
        cursor_poll(app, cur_ms);
    if (app->page == PAGE_DETAILS && app->popup_kind == MENU_NONE) {
        static const epass_ramp_tier_t detail_tiers[] = {
            { 0u, 72u }, { 1000u, 144u }, { 2400u, 240u }
        };
        if (epass_adjust_poll_ex(&app->details_adjust, cur_ms, 140u, &held)) {
            int px = (int)epass_ramp_step(detail_tiers, 3u, held);
            lv_obj_scroll_by(app->details_list, 0,
                             app->details_adjust.dir < 0 ? sy(app, px) : -sy(app, px),
                             LV_ANIM_OFF);
        }
    }
    if (app->setting_edit_open && epass_editor_tick(&app->editor, cur_ms) == EPASS_EDIT_CHANGED)
        setting_edit_refresh(app);
    epass_volume_overlay_tick(&app->volume);
    epass_key_indicator_tick(&app->key_indicator);
    epass_nav_tick(&app->nav);
}

static bool tick(void *user)
{
    sonix_app_t *app = user;
    if (stopping || app->exit_requested)
        return false;
    uint32_t t0 = now_ms();
    input(app);
    if (stopping || app->exit_requested)
        return false;
    uint32_t now = now_ms();
    if (sonix_sleep_timer_is_track_end(&app->sleep_timer) &&
        !atomic_load(&app->audio.stop_after_current) &&
        atomic_load(&app->audio.state) == MUSIC_FINISHED) {
        sonix_sleep_timer_clear(&app->sleep_timer);
        update_settings(app);
        notify("播完本曲，已自动停止播放");
    } else if (sonix_sleep_timer_expired(&app->sleep_timer, now)) {
        state_commit(app, SONIX_PERSIST_CFG | SONIX_PERSIST_QUEUE);
        music_audio_stop(&app->audio);
        sonix_sleep_timer_clear(&app->sleep_timer);
        update_settings(app);
        notify("定时结束，已停止播放");
    } else if (app->page == PAGE_LIST && app->list_mode == LIST_SETTINGS &&
               sonix_sleep_timer_remaining(&app->sleep_timer, now) !=
                   app->shown_sleep_minutes) {
        update_settings(app);
    }
    refresh_state(app);
    update_scan_modal(app);
    update_bench_status(app);
    if (app->toast_until && (int32_t)(now_ms() - app->toast_until) >= 0) {
        lv_obj_add_flag(app->toast, LV_OBJ_FLAG_HIDDEN);
        app->toast_until = 0;
    }
    uint32_t wait = lv_timer_handler();
    if (wait > 20)
        wait = 20;
    if (wait < 2)
        wait = 2;
    struct pollfd fds[HAL_INPUT_MAX_FDS];
    int n = app->platform.input.fd_count;
    if (n > HAL_INPUT_MAX_FDS)
        n = HAL_INPUT_MAX_FDS;
    for (int i = 0; i < n; ++i) {
        fds[i].fd = app->platform.input.fds[i];
        fds[i].events = POLLIN;
        fds[i].revents = 0;
    }
    uint32_t t1 = now_ms();
    if (n)
        (void)poll(fds, (nfds_t)n, (int)wait);
    else
        hal_idle(wait);
    uint32_t t2 = now_ms();
    unsigned work_ms = t1 - t0;
    if (app->vis_frame_rendered) {
        app->vis_frame_rendered = false;
        unsigned sample_ms = work_ms + 8u;
        if (sample_ms > 80u)
            sample_ms = 80u;
        if (app->vis_ui_ema_q4 == 0)
            app->vis_ui_ema_q4 = sample_ms << 4;
        else
            app->vis_ui_ema_q4 = (unsigned)((int)app->vis_ui_ema_q4 +
                                            ((((int)(sample_ms << 4)) - (int)app->vis_ui_ema_q4) >> 3));
        atomic_store_explicit(&app->audio.vis_ui_comp_ms,
                              (app->vis_ui_ema_q4 + 8u) >> 4, memory_order_relaxed);
    }
    int sched_over = (int)(t2 - t1) - (int)wait;
    ++app->ui_ticks;
    app->ui_work_ms += work_ms;
    if (work_ms > app->ui_max_ms) app->ui_max_ms = work_ms;
    if (work_ms >= 35u) ++app->ui_over35;
    if (sched_over >= 35) ++app->ui_sched_over35;
    if (sched_over > 0 && (unsigned)sched_over > app->ui_sched_max_ms)
        app->ui_sched_max_ms = (unsigned)sched_over;
    return true;
}

int main(int argc, char **argv)
{
    if (argc == 3 && !strcmp(argv[1], "--probe"))
        return music_audio_probe(argv[2]);
    if (argc == 4 && !strcmp(argv[1], "--snapshot"))
        return snapshot(argv[2], argv[3]);
    if (argc > 2)
        return 2;
    static sonix_app_t app;
    current_app = &app;
    app.shown_track_seq = UINT_MAX;
    app.shown_lib_ver = UINT_MAX;
    app.shown_state = -1;
    app.shown_mode = -1;
    app.shown_elapsed = UINT_MAX;
    app.shown_elapsed_ms = UINT_MAX;
    app.shown_duration = UINT_MAX;

    sonix_state_init(&app.state_cfg, "/sd/.sonix_music");
    sonix_state_load(&app.state_cfg);
    if (app.state_cfg.startup_vol_cap > 0 &&
        app.state_cfg.volume > app.state_cfg.startup_vol_cap) {
        app.state_cfg.volume = app.state_cfg.startup_vol_cap;
    }
    cfg_writer_start(&app);
    music_audio_init(&app.audio, app.state_cfg.play_mode);
    app.audio.keep_pcm = true;
    app.session_start_ms = now_ms();
    atomic_store(&app.audio.volume, app.state_cfg.volume);
    atomic_store(&app.audio.force_16bit, app.state_cfg.force_16bit);
    atomic_store(&app.audio.rg_enabled, app.state_cfg.rg_enabled);
    atomic_store(&app.audio.vis_delay_ms, app.state_cfg.vis_delay_ms);

    if (!iv_platform_init(&app.platform)) {
        cfg_writer_stop(&app);
        music_audio_destroy(&app.audio);
        sonix_state_free(&app.state_cfg);
        return 1;
    }
    setup_display(&app);
    signal(SIGINT, stop_signal);
    signal(SIGTERM, stop_signal);

    const char *font_path = resolve_font_path();
    app.font_mini = lv_freetype_font_create(font_path,
        LV_FREETYPE_FONT_RENDER_MODE_BITMAP, (uint32_t)sy(&app, 14),
        LV_FREETYPE_FONT_STYLE_NORMAL);
    app.font_small = lv_freetype_font_create(font_path,
        LV_FREETYPE_FONT_RENDER_MODE_BITMAP, (uint32_t)sy(&app, 16),
        LV_FREETYPE_FONT_STYLE_NORMAL);
    app.font_body = lv_freetype_font_create(font_path,
        LV_FREETYPE_FONT_RENDER_MODE_BITMAP, (uint32_t)sy(&app, 18),
        LV_FREETYPE_FONT_STYLE_NORMAL);
    app.font_large = lv_freetype_font_create(font_path,
        LV_FREETYPE_FONT_RENDER_MODE_BITMAP, (uint32_t)sy(&app, 26),
        LV_FREETYPE_FONT_STYLE_NORMAL);
    app.cover_visible = app.state_cfg.cover_visible;
    epass_nav_init(&app.nav, nav_back, &app);
    epass_nav_set_long_enter(&app.nav, ENTER_HOLD_MS, long_context, &app);
    epass_nav_set_long_back(&app.nav, BACK_HOLD_MS, long_back, &app);
    epass_volume_overlay_init(&app.volume, volume_get, volume_set, &app);
    epass_key_indicator_init(&app.key_indicator, app.font_body, app.font_small);
    home_ui(&app);
    list_ui(&app);
    search_ui(&app);
    details_ui(&app);
    player_ui(&app);
    settings_ui(&app);
    popup_menu_ui(&app);
    scan_modal_ui(&app);
    exit_ui(&app);
    if (app.state_cfg.vis_mode != VIS_MODE_OFF)
        apply_vis_mode(&app, app.state_cfg.vis_mode);
    if (app.state_cfg.lyrics_visible)
        set_lyrics_overlay(&app, true, false);
    app.toast = label(lv_layer_top(), app.font_body, 0xffffff, sx(&app, 20),
                      sy(&app, 330), sx(&app, 320), sy(&app, 45), "");
    lv_obj_set_style_bg_color(app.toast, lv_color_hex(0x303030), 0);
    lv_obj_set_style_bg_opa(app.toast, LV_OPA_90, 0);
    lv_obj_set_style_text_align(app.toast, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_add_flag(app.toast, LV_OBJ_FLAG_HIDDEN);

    cover_worker_start(&app);
    bool has_db = music_db_exists_populated("/sd/.sonix_music/library.sqlite");
    music_library_begin_async_ex(&app.library, "/sd/music", !has_db);
    lv_label_set_text(app.home_status, !has_db ? "首次扫描曲库..." : "正在检查曲库...");
    show_page(&app, PAGE_HOME);
    if (!has_db)
        open_scan_modal(&app, true);

    const char *initial = argc == 2 ? argv[1] : NULL;
    if (!app.scan_blocking && initial && initial[0]) {
        char *single[1] = {(char *)initial};
        start_track_paths(&app, single, 1, 0, 0);
    } else if (!app.scan_blocking && app.state_cfg.resume_mode != SONIX_RESUME_OFF) {
        char **qpaths = NULL;
        size_t qcount = sonix_state_load_queue(&app.state_cfg, &qpaths);
        if (qcount > 0 && qpaths) {
            size_t valid_count = 0;
            unsigned target_idx = 0;
            bool matched_last = false;
            for (size_t i = 0; i < qcount; ++i) {
                if (qpaths[i] && access(qpaths[i], F_OK) == 0) {
                    if (app.state_cfg.last_track[0] &&
                        !strcmp(qpaths[i], app.state_cfg.last_track)) {
                        target_idx = (unsigned)valid_count;
                        matched_last = true;
                    } else if (!matched_last && i == app.state_cfg.queue_idx) {
                        target_idx = (unsigned)valid_count;
                    }
                    qpaths[valid_count++] = qpaths[i];
                } else {
                    free(qpaths[i]);
                }
            }
            if (valid_count > 0) {
                bool start_paused = (app.state_cfg.resume_mode == SONIX_RESUME_PAUSED);
                if (music_audio_play_queue_ex(&app.audio, qpaths, (unsigned)valid_count,
                                              target_idx, app.state_cfg.last_ms, start_paused)) {
                    app.shown_saved_queue_ver = atomic_load(&app.audio.queue_version);
                    if (!start_paused) {
                        app.player_return = PAGE_HOME;
                        show_page(&app, PAGE_PLAYER);
                    }
                }
            }
            for (size_t i = 0; i < valid_count; ++i)
                free(qpaths[i]);
            free(qpaths);
        }
    }

    hal_input_event_t stale;
    while (hal_input_next_event(&app.platform.input, &stale)) {}
    hal_run(tick, &app);

    if (app.bench_active) {
        atomic_store(&app.bench_cancel, true);
        pthread_join(app.bench_thread, NULL);
        app.bench_active = false;
    }
    state_commit(&app, SONIX_PERSIST_CFG | SONIX_PERSIST_QUEUE);
    cfg_writer_stop(&app);
    cover_worker_stop(&app);
    music_audio_destroy(&app.audio);
    write_profile(&app);
    lyrics_free(&app.lyrics);
    sonix_vis_free(&app.vis);
    sonix_cover_free(&app.cover);
    sonix_cover_free(&app.ctx_cover);
    music_index_list_close(&app.items);
    free(app.queue_slots);
    music_groups_close(&app.groups);
    epass_volume_overlay_deinit(&app.volume);
    epass_key_indicator_deinit(&app.key_indicator);
    epass_nav_deinit(&app.nav);
    lv_display_set_user_data(app.platform.display, &app.platform);
    iv_platform_destroy(&app.platform);
    free_lyric_render_buffers(&app);
    free(app.partial_buf);
    if (app.font_mini)
        lv_freetype_font_delete(app.font_mini);
    if (app.font_small)
        lv_freetype_font_delete(app.font_small);
    if (app.font_body)
        lv_freetype_font_delete(app.font_body);
    if (app.font_large)
        lv_freetype_font_delete(app.font_large);
    music_browser_close(&app.browser);
    free(app.browser_dir);
    music_library_close(&app.library);
    sonix_state_free(&app.state_cfg);
    return 0;
}
