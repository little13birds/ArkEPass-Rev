#ifndef SONIX_APP_H
#define SONIX_APP_H

#include "audio.h"
#include "cover.h"
#include "duration.h"
#include "epass_editor.h"
#include "epass_key_indicator.h"
#include "epass_nav.h"
#include "epass_theme.h"
#include "epass_timeline.h"
#include "epass_cue.h"
#include "epass_volume_overlay.h"
#include "hal_run.h"
#include "library.h"
#include "lyrics.h"
#include "platform.h"
#include "sleep_timer.h"
#include "sonix_icons.h"
#include "state.h"
#include "tags.h"
#include "vis.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifndef FONT_BODY_PATH
#define FONT_BODY_PATH "/usr/share/fonts/epass/SourceHanSansSC-Regular.otf"
#endif

enum {
    LIST_ROWS = 11,
    POPUP_MAX_ITEMS = 8,
    MORE_ITEMS = 8,
    QUICK_ITEMS = 8,
    LYRICS_VIEW_LINES = 5,
    LYRIC_CACHE_LINES = LYRICS_VIEW_LINES + 1,
    ENTER_HOLD_MS = EPASS_KEY_HOLD_MS,
    QUICK_HOLD_MS = EPASS_QUICK_HOLD_MS,
    BACK_HOLD_MS = EPASS_KEY_HOLD_MS,
    INITIAL_VOLUME = 10,
    PLAYCOUNT_MIN_MS = 10000,
    HOME_TILES = 8,
    CATEGORY_TILES = 6,
    SETTINGS_ITEMS = 12,
    SEARCH_BTNS = 40,
    SEARCH_MENU_ITEMS = 5,
    BENCH_MAX_FILES = 16,
    NAV_STACK_MAX = 12,
};

typedef enum {
    PAGE_HOME,
    PAGE_LIST,
    PAGE_SEARCH,
    PAGE_PLAYER,
    PAGE_DETAILS,
} page_t;

typedef enum {
    LIST_ALL = 0,
    LIST_CATEGORIES,
    LIST_GROUPS,
    LIST_GROUP_TRACKS,
    LIST_FAVS,
    LIST_MOST_PLAYED,
    LIST_QUEUE,
    LIST_SEARCH,
    LIST_BROWSER,
    LIST_SETTINGS,
    LIST_GUIDE,
} list_mode_t;

typedef enum {
    MENU_NONE = 0,
    MENU_MORE,
    MENU_PLAY_TOOLS,
    MENU_AB_EDIT,
    MENU_CUE_MARKS,
    MENU_RECORDING_TOOLS,
    MENU_RECORD_MARK_EDIT,
    MENU_QUICK,
    MENU_CONTEXT,
    MENU_SEARCH,
    MENU_PLAYLIST_PICK,
} popup_menu_kind_t;

typedef enum {
    KBD_MODE_SEARCH = 0,
    KBD_MODE_SAVE_QUEUE,
    KBD_MODE_RENAME_PLAYLIST,
    KBD_MODE_NEW_PLAYLIST,
} kbd_mode_t;

typedef struct {
    page_t page;
    list_mode_t list_mode;
    music_group_kind_t group_kind;
    char key[256];
    char child_key[256];
    size_t offset;
    size_t focus_idx;
} nav_entry_t;

typedef struct {
    epass_adjust_t adjust;
    bool press_at_edge;
} cursor_ctrl_t;

typedef struct {
    sonix_state_t state_cfg;
    music_audio_t audio;
    bool cover_visible;
    bool lyrics_visible;
    sonix_vis_mode_t vis_mode;
    sonix_sleep_timer_t sleep_timer;
    bool counted_current;
    pthread_t cfg_thread;
    pthread_mutex_t cfg_mu;
    pthread_cond_t cfg_cv;
    sonix_state_t cfg_pending;
    unsigned persist_flags;
    char **persist_queue;
    unsigned persist_queue_count;
    char **persist_favs;
    size_t persist_fav_count;
    sonix_playcount_t *persist_counts;
    size_t persist_count_len;
    bool cfg_ready, cfg_stop;
    unsigned shown_saved_queue_ver, playback_count_seq;
    bool session_available;
    /* Everything below belongs to the foreground UI and is rebuilt on attach. */
    iv_platform_t platform;
    void *partial_buf;
    music_library_t library;
    music_browser_t browser;
    music_group_list_t groups;
    music_index_list_t items;
    char *browser_dir;
    char group_title[128];
    music_group_kind_t group_kind;

    sonix_cover_t cover;
    epass_nav_t nav;
    epass_volume_overlay_t volume;
    bool volume_dirty;
    epass_key_indicator_t key_indicator;

    /* Async cover decode worker */
    pthread_t cover_thread;
    bool cover_thread_active;
    pthread_mutex_t cover_mu;
    pthread_cond_t cover_cv;
    bool cover_mu_ready;
    bool cover_stop;
    char cover_req_path[1024];
    int cover_req_px;
    unsigned cover_req_seq;
    sonix_cover_t cover_ready;
    unsigned cover_ready_seq;
    bool cover_ready_has;
    char cover_loaded_path[1024];

    sonix_cover_t ctx_cover;
    char ctx_cover_req_path[1024];
    int ctx_cover_req_px;
    unsigned ctx_cover_req_seq;
    sonix_cover_t ctx_cover_ready;
    unsigned ctx_cover_ready_seq;
    bool ctx_cover_ready_has;

    lv_font_t *font_mini, *font_small, *font_body, *font_large;
    lv_obj_t *home, *tracks, *search_page, *player, *details_page;
    lv_obj_t *home_tiles[HOME_TILES];
    lv_obj_t *setting_edit_overlay, *setting_edit_title, *setting_edit_value, *setting_edit_desc;
    bool setting_edit_open;
    int setting_edit_id;
    char bench_status_text[160];
    pthread_t bench_thread;
    atomic_bool bench_cancel, bench_done;
    atomic_uint bench_current;
    bool bench_active;
    unsigned bench_count, bench_shown;
    char bench_names[BENCH_MAX_FILES][64];
    char bench_paths[BENCH_MAX_FILES][1024];
    music_decode_benchmark_t bench_results[BENCH_MAX_FILES];
    bool bench_ok[BENCH_MAX_FILES];
    unsigned long long ui_ticks, ui_work_ms, ui_max_ms, ui_over35;
    unsigned long long ui_sched_over35, ui_sched_max_ms;
    uint32_t session_start_ms;
    char mini_path[1024];
    char mini_label[192];
    bool mini_has_cur;
    unsigned mini_lib_ver, resume_lib_ver;
    char resume_checked_path[1024];
    bool resume_exists;
    lv_obj_t *home_status, *home_mini, *home_mini_label;

    lv_obj_t *list_rows[LIST_ROWS], *list_names[LIST_ROWS], *list_values[LIST_ROWS];
    lv_obj_t *list_tags[LIST_ROWS];
    char list_name_cache[LIST_ROWS][128], list_sub_cache[LIST_ROWS][192], list_meta_cache[LIST_ROWS][128],
         list_badge_cache[LIST_ROWS][40], list_val_cache[LIST_ROWS][64];
    uint32_t list_badge_color[LIST_ROWS];
    lv_obj_t *list_heading, *list_idx_lbl, *list_status, *list_page, *list_info_panel;
    lv_obj_t *list_mini, *list_mini_label;
    lv_obj_t *list_info_title, *list_info_meta, *list_scope_lbl, *list_scroll_thumb;
    char list_idx_cache[LIST_ROWS][16];
    size_t list_focus_row;
    cursor_ctrl_t cursor_ctrl;
    epass_adjust_t details_adjust;
    epass_editor_t editor;

    lv_obj_t *search_input_box, *search_input_icon, *search_query_lbl,
             *search_close_btn, *search_close_lines[2];
    lv_point_precise_t search_close_pts[2][2];
    lv_obj_t *search_bksp_btn, *search_clear_btn, *search_scope_btn, *search_keys[36];
    lv_obj_t *search_scope_lbl;
    char search_query[48];
    char kbd_text[48];
    char kbd_target_name[128];
    kbd_mode_t kbd_mode;
    music_search_scope_t search_scope;
    char playlist_pick_names[POPUP_MAX_ITEMS][128];
    size_t playlist_pick_count;
    size_t playlist_pick_track;
    size_t playlist_pick_items[EPASS_CUE_MAX], playlist_pick_items_count;
    size_t context_track_pos;

    lv_obj_t *player_cover_area, *player_cover_icon, *player_cover_img, *player_cover_blur_img, *player_cover_vis_img;
    lv_obj_t *lyrics_scrim, *lyrics_box, *lyrics_labels[LYRICS_VIEW_LINES];
    lv_obj_t *lyrics_image, *lyrics_canvas;
    lv_draw_buf_t *lyrics_bitmap, *lyrics_scratch;
    struct {
        int index;
        lv_draw_buf_t *masks[2];
        lv_area_t bounds[2];
    } lyric_cache[LYRIC_CACHE_LINES];
    unsigned lyrics_prefetch_step;
    lyrics_t lyrics;
    int shown_lyric_line;
    sonix_vis_t vis;
    uint32_t last_vis_ms;
    uint32_t vis_fps_win_ms;
    unsigned vis_fps_frames;
    unsigned vis_ui_ema_q4;
    bool vis_frame_rendered;
    lv_obj_t *player_title, *player_detail, *player_play_icon, *player_repeat_icon;
    lv_obj_t *player_time, *player_total, *player_progress, *player_status;
    lv_obj_t *repeat_btn, *prev_btn, *play_btn, *next_btn, *more_btn;
    bool seek_editing;
    bool seek_dirty;
    epass_adjust_t seek_adjust;
    unsigned seek_preview_ms;
    epass_timeline_t timeline;
    bool ab_edit, ab_range, ab_was_paused, ab_auditioned;
    unsigned seek_duration_ms;
    int seek_release_key;
    unsigned ab_a, ab_b, ab_cursor, ab_original, ab_duration, ab_track, ab_queue;
    unsigned ab_cursor_before, ab_saved_a, ab_saved_b;
    epass_cue_t *cue;
    char cue_path[1024], cue_document[1024], cue_media[1024];
    bool cue_virtual, cue_full_view;
    bool recording_session, recording_pick_edit, recording_cursor_edit;
    bool recording_cursor_visible;
    unsigned recording_mark_selected, recording_cursor_ms, recording_cursor_before;
    char recording_return[1024];
    uint32_t cue_marks[EPASS_CUE_MAX];
    unsigned cue_mark_numbers[EPASS_CUE_MAX];
    unsigned cue_chapter, cue_menu_page;
    int player_skip_dir;
    uint32_t player_skip_start_ms;
    bool player_skip_fired;

    /* Unified popup menu overlay (replaces more/quick/context/search overlays) */
    lv_obj_t *popup_overlay, *popup_title, *popup_card, *popup_divider;
    lv_obj_t *popup_thumb_box, *popup_thumb_img, *popup_thumb_icon;
    lv_obj_t *popup_info_sub, *popup_info_meta;
    lv_obj_t *popup_btns[POPUP_MAX_ITEMS], *popup_labels[POPUP_MAX_ITEMS];
    lv_obj_t *popup_dividers[POPUP_MAX_ITEMS - 1];
    popup_menu_kind_t popup_kind;
    size_t popup_count;
    lv_obj_t *popup_prev_focus;
    bool more_quick;
    bool quick_return_player;

    /* Staged library scan progress modal */
    lv_obj_t *scan_overlay, *scan_title_lbl, *scan_stage_lbl, *scan_bar,
             *scan_count_lbl, *scan_log_lbl, *scan_btn, *scan_btn_lbl;
    bool scan_modal_open;
    bool scan_modal_startup;
    bool scan_blocking;
    unsigned shown_scan_seq;
    uint32_t scan_ui_ms;
    bool scan_was_active;
    char scan_log_lines[4][88];

    lv_obj_t *exit_overlay, *exit_title_lbl, *exit_sub_lbl, *exit_btns[3], *exit_btn_labels[3];
    unsigned exit_count;
    bool background_requested;
    bool exit_open;
    bool exit_is_scan_cancel;
    bool exit_is_delete_playlist;
    char confirm_playlist_name[128];
    bool key4_down;
    bool key4_stage2_armed;
    bool key4_quick_fired;
    uint32_t key4_down_ms;

    char context_path[1024];
    size_t context_focus_row;
    size_t context_queue_pos;
    bool context_is_node;
    size_t context_node_pos;

    lv_obj_t *details_hdr_label, *details_list, *details_text;
    bool details_is_sysinfo;
    uint32_t last_sysinfo_ms;
    uint64_t prev_cpu_total, prev_cpu_idle;
    int prev_cpu_pct;

    lv_obj_t *toast;
    uint32_t toast_until;
    unsigned shown_sleep_minutes;

    page_t page, player_return, details_return;
    list_mode_t list_mode;
    size_t list_offset;
    unsigned home_focus_index;
    size_t settings_focus_idx;
    size_t search_focus_idx;
    nav_entry_t nav_stack[NAV_STACK_MAX];
    size_t nav_depth;
    unsigned shown_track_seq, shown_elapsed, shown_elapsed_ms, shown_duration;
    char shown_track_path[1024];
    unsigned shown_lib_ver;
    uint32_t last_library_ui_ms;
    unsigned shown_queue_ver;
    unsigned *queue_slots;
    int shown_state, shown_mode;
    bool resume_handled;
    bool user_enter_dispatch;
    bool exit_requested;
} sonix_app_t;

extern sonix_app_t *current_app;

static inline int sx(const sonix_app_t *app, int n)
{
    return n * app->platform.width / 360;
}

static inline int sy(const sonix_app_t *app, int n)
{
    return n * app->platform.height / 640;
}

static inline int wrap_range(int val, int dir, int lo, int hi)
{
    int span = hi - lo + 1;
    return lo + (((val - lo + dir) % span + span) % span);
}

static inline int clamp_int(int val, int lo, int hi)
{
    return val < lo ? lo : (val > hi ? hi : val);
}

static inline unsigned vis_fps_cap_interval(unsigned fps)
{
    if (fps == 15u)
        return 66u;
    if (fps == 22u)
        return 45u;
    return 33u;
}

/* Core UI / navigation / playback actions (sonix_main.c) */
const char *resolve_font_path(void);
uint32_t now_ms(void);
void font(lv_obj_t *obj, const lv_font_t *value, uint32_t color);
lv_obj_t *label(lv_obj_t *parent, const lv_font_t *f, uint32_t color,
                int x, int y, int w, int h, const char *text);
lv_obj_t *box(lv_obj_t *parent, int x, int y, int w, int h, int radius, uint32_t bg);
lv_obj_t *icon(lv_obj_t *parent, const lv_image_dsc_t *src, int x, int y);
void notify(const char *message);
const char *mode_name(play_mode_t mode);
void mmss(unsigned sec, char out[16]);

void show_page(sonix_app_t *app, page_t page);
void populate_page_nav(sonix_app_t *app, page_t page);
void update_list(sonix_app_t *app);
void set_list_focus(sonix_app_t *app, size_t row);
void back(sonix_app_t *app);
void nav_back(void *user);
void long_back(void *user);
void long_context(void *user);
unsigned volume_get(void *user);
void volume_set(void *user, unsigned value);
void volume_open(void *user);

void start_from_indices(sonix_app_t *app, const music_index_list_t *list,
                        size_t start_pos, unsigned seek_ms);
void open_all_tracks(sonix_app_t *app);
void open_categories(sonix_app_t *app);
void open_groups(sonix_app_t *app, music_group_kind_t kind, const char *title);
void open_group_tracks(sonix_app_t *app, music_group_kind_t kind, const char *title);
bool open_current_group(sonix_app_t *app, music_group_kind_t kind);
void rebuild_favs(sonix_app_t *app);
void rebuild_most_played(sonix_app_t *app);
void open_favs(sonix_app_t *app);
void open_most_played(sonix_app_t *app);
void rebuild_active_queue(sonix_app_t *app);
void open_active_queue(sonix_app_t *app);
void open_settings(sonix_app_t *app);
void open_guide(sonix_app_t *app);
void open_guide_topic(sonix_app_t *app, size_t index);
size_t guide_topic_count(void);
const char *guide_topic_title(size_t index);
void start_library_rescan(sonix_app_t *app, bool force, bool startup_initial);
void rebuild_current_list(sonix_app_t *app);
void present_list_at(sonix_app_t *app, list_mode_t mode, size_t target_pos);
bool open_browser_at(sonix_app_t *app, char *directory, const char *select_name,
                     size_t offset, size_t focus_row);
bool open_browser(sonix_app_t *app, char *directory);
void open_player_cb(lv_event_t *event);
void update_search_header(sonix_app_t *app);
size_t list_total_count(const sonix_app_t *app);
size_t context_btn_count(const sonix_app_t *app);

/* Navigation view stack & unified cursor controller (sonix_nav.c) */
const char *group_kind_title(music_group_kind_t kind);
void nav_stack_clear(sonix_app_t *app);
void nav_push_current(sonix_app_t *app, const char *child_key);
bool nav_pop_restore(sonix_app_t *app);
page_t nav_stack_top_page(const sonix_app_t *app);
void move_list_to_index(sonix_app_t *app, size_t next_pos);
void cursor_cancel(sonix_app_t *app);
bool cursor_handle_key(sonix_app_t *app, const hal_input_event_t *event, uint32_t now);
void cursor_poll(sonix_app_t *app, uint32_t now);

void apply_vis_mode(sonix_app_t *app, sonix_vis_mode_t mode);
void refresh_lyrics_view(sonix_app_t *app, unsigned elapsed_ms, unsigned duration);
void reset_lyric_cache(sonix_app_t *app);
void free_lyric_render_buffers(sonix_app_t *app);
void set_lyrics_overlay(sonix_app_t *app, bool show, bool animate);
void update_more_overlay(sonix_app_t *app);
void update_repeat_icon(sonix_app_t *app, play_mode_t mode);
void key_indicator_actions(sonix_app_t *app, hal_key_t key,
                           const char **short_action,
                           const char **long_action, uint32_t *hold_ms);

void home_ui(sonix_app_t *app);
void list_ui(sonix_app_t *app);
void search_ui(sonix_app_t *app);
void player_ui(sonix_app_t *app);
void popup_menu_ui(sonix_app_t *app);
void popup_close(sonix_app_t *app, bool restore_focus);
void open_play_tools(sonix_app_t *app);
void open_quick_menu(sonix_app_t *app);
void scan_modal_ui(sonix_app_t *app);
void open_scan_modal(sonix_app_t *app, bool startup_initial);
void close_scan_modal(sonix_app_t *app);
void update_scan_modal(sonix_app_t *app);
void exit_ui(sonix_app_t *app);
bool sonix_foreground_ui_build(sonix_app_t *app);
void sonix_foreground_ui_release(sonix_app_t *app, bool hardware);

/* Background workers & persistence (sonix_workers.c) */
void cover_worker_start(sonix_app_t *app);
void cover_worker_stop(sonix_app_t *app);
void request_cover_async(sonix_app_t *app, const char *path, int target_px);
void request_ctx_cover_async(sonix_app_t *app, const char *path, int target_px);
typedef enum {
    SONIX_PERSIST_CFG    = 1u << 0,
    SONIX_PERSIST_QUEUE  = 1u << 1,
    SONIX_PERSIST_FAVS   = 1u << 2,
    SONIX_PERSIST_COUNTS = 1u << 3,
} sonix_persist_flags_t;

void cfg_writer_start(sonix_app_t *app);
void cfg_writer_stop(sonix_app_t *app);
void state_commit(sonix_app_t *app, unsigned flags);
void start_benchmark(sonix_app_t *app);
void update_bench_status(sonix_app_t *app);

/* Details & sysinfo screen (sonix_details.c) */
void populate_details(sonix_app_t *app, const char *file, const sonix_tags_t *tags,
                      unsigned duration_sec);
void populate_sysinfo(sonix_app_t *app);
void open_sysinfo_page(sonix_app_t *app);
void open_details_for_path(sonix_app_t *app, const char *path);
void open_details_page(sonix_app_t *app);
void details_ui(sonix_app_t *app);

/* Settings rows & edit overlay (sonix_settings.c) */
bool setting_is_multi(int id);
bool setting_bounds(int id, int *lo, int *hi);
void setting_item_display(const sonix_app_t *app, size_t idx,
                          char *title_out, size_t title_sz,
                          char *val_out, size_t val_sz,
                          char *desc_out, size_t desc_sz);
void setting_activate_item(sonix_app_t *app, size_t idx);
void setting_edit_refresh(sonix_app_t *app);
void setting_edit_step(sonix_app_t *app, int delta, bool clamp_bounds);
void setting_edit_close(sonix_app_t *app, bool save);
void update_settings(sonix_app_t *app);
void transient_open(sonix_app_t *app);
void transient_close(void);
void transient_dispose(void);
void transient_tick(void);
bool transient_visible(void);
void transient_key(sonix_app_t *app, hal_key_t key);
void settings_ui(sonix_app_t *app);

/* Diagnostics & headless snapshot smoke test (sonix_snapshot.c) */
void write_profile(sonix_app_t *app);
int snapshot(const char *page_name, const char *path);

#endif
