#define _POSIX_C_SOURCE 200809L
#include "sonix_app.h"
#include "sonix_paths.h"

#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static bool load_real_snapshot_library(sonix_app_t *app, const char *db_path)
{
    sqlite3 *db = NULL;
    if (!db_path || !db_path[0] ||
        sqlite3_open_v2(db_path, &db, SQLITE_OPEN_READONLY, NULL) != SQLITE_OK) {
        if (db) sqlite3_close(db);
        return false;
    }
    sqlite3_stmt *stmt = NULL;
    const char *sql =
        "SELECT t.path, IFNULL(t.title,''), IFNULL(t.artist,''), IFNULL(t.album,''), "
        "IFNULL(t.album_artist,''), IFNULL(t.genre,''), IFNULL(t.year,0), "
        "IFNULL(t.track_no,0), IFNULL(t.disc_no,0), IFNULL(t.has_tags,1), "
        "IFNULL(s.k_path,''), IFNULL(s.k_title,''), IFNULL(s.k_artist,''), "
        "IFNULL(s.k_album,''), IFNULL(s.k_genre,'') "
        "FROM tracks t LEFT JOIN search_cache s ON s.path = t.path "
        "ORDER BY t.path COLLATE NOCASE;";
    if (sqlite3_prepare_v2(db, sql, -1, &stmt, NULL) != SQLITE_OK) {
        sqlite3_close(db);
        return false;
    }
    size_t cap = 0;
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        if (app->library.count == cap) {
            size_t next = cap ? cap * 2u : 64u;
            char **tr = realloc(app->library.tracks, next * sizeof(*tr));
            sonix_tags_t *tg = realloc(app->library.tags, next * sizeof(*tg));
            char **sk = realloc(app->library.search_keys,
                                next * MUSIC_SEARCH_SCOPES * sizeof(*sk));
            if (!tr || !tg || !sk) {
                free(tr ? tr : app->library.tracks);
                free(tg ? tg : app->library.tags);
                free(sk ? sk : app->library.search_keys);
                app->library.tracks = NULL;
                app->library.tags = NULL;
                app->library.search_keys = NULL;
                app->library.count = 0;
                sqlite3_finalize(stmt);
                sqlite3_close(db);
                return false;
            }
            app->library.tracks = tr;
            app->library.tags = tg;
            app->library.search_keys = sk;
            cap = next;
        }
        size_t i = app->library.count++;
        const char *p = (const char *)sqlite3_column_text(stmt, 0);
        app->library.tracks[i] = strdup(p ? p : "");
        sonix_tags_t *t = &app->library.tags[i];
        memset(t, 0, sizeof(*t));
        snprintf(t->title, sizeof(t->title), "%s", (const char *)sqlite3_column_text(stmt, 1));
        snprintf(t->artist, sizeof(t->artist), "%s", (const char *)sqlite3_column_text(stmt, 2));
        snprintf(t->album, sizeof(t->album), "%s", (const char *)sqlite3_column_text(stmt, 3));
        snprintf(t->album_artist, sizeof(t->album_artist), "%s", (const char *)sqlite3_column_text(stmt, 4));
        snprintf(t->genre, sizeof(t->genre), "%s", (const char *)sqlite3_column_text(stmt, 5));
        t->year = sqlite3_column_int(stmt, 6);
        t->track_number = sqlite3_column_int(stmt, 7);
        t->disc_number = sqlite3_column_int(stmt, 8);
        t->has_tags = sqlite3_column_int(stmt, 9) != 0;
        for (int s = 0; s < MUSIC_SEARCH_SCOPES; ++s) {
            const char *k = (const char *)sqlite3_column_text(stmt, 10 + s);
            app->library.search_keys[i * MUSIC_SEARCH_SCOPES + (size_t)s] = strdup(k ? k : "");
        }
    }
    sqlite3_finalize(stmt);
    sqlite3_close(db);
    app->library.root = strdup("/sd/music");
    return app->library.count > 0;
}

void write_profile(sonix_app_t *app)
{
    const char *tmp = SONIX_DATA_DIR "/profile-last.txt.tmp";
    const char *path = SONIX_DATA_DIR "/profile-last.txt";
    FILE *file = fopen(tmp, "wb");
    if (!file)
        return;
    fprintf(file, "Sonix performance profile 1\n");
    fprintf(file, "session_ms=%u ui_ticks=%llu ui_work_ms=%llu ui_max_ms=%llu "
                  "ui_over35=%llu sched_over35=%llu sched_max_ms=%llu\n",
            now_ms() - app->session_start_ms, app->ui_ticks, app->ui_work_ms,
            app->ui_max_ms, app->ui_over35, app->ui_sched_over35,
            app->ui_sched_max_ms);
    fprintf(file, "pcm_ok=%u pcm_epipe=%u pcm_error=%u partial=%u recovery=%u "
                  "decode_waits=%u decode_wait_ms=%u decode_wait_max_us=%u "
                  "decode_blocks=%u decode_ms=%u decode_max_us=%u\n",
            atomic_load(&app->audio.writes_ok), atomic_load(&app->audio.writes_epipe),
            atomic_load(&app->audio.writes_err), atomic_load(&app->audio.partial_writes),
            atomic_load(&app->audio.recov_count), atomic_load(&app->audio.decode_waits),
            atomic_load(&app->audio.decode_wait_ms),
            atomic_load(&app->audio.decode_wait_max_us),
            atomic_load(&app->audio.decode_blocks), atomic_load(&app->audio.decode_ms),
            atomic_load(&app->audio.decode_max_us));
    fprintf(file, "benchmark_files=%u output_s32=%uHz stereo; limit=20s/file\n",
            app->bench_count, MUSIC_RATE);
    for (unsigned i = 0; i < app->bench_count; ++i) {
        const music_decode_benchmark_t *r = &app->bench_results[i];
        fprintf(file, "%s ok=%u frames=%llu wall_ms=%u decode_ms=%u "
                      "max_block_us=%u error=%d\n", app->bench_names[i],
                app->bench_ok[i] ? 1u : 0u, r->frames, r->wall_ms,
                r->decode_ms, r->max_block_us, r->error);
    }
    int write_ok = fflush(file) == 0 && fsync(fileno(file)) == 0;
    int close_ok = fclose(file) == 0;
    if (write_ok && close_ok) {
        if (rename(tmp, path) != 0)
            (void)remove(tmp);
    } else {
        (void)remove(tmp);
    }
}

static void snapshot_flush(lv_display_t *display, const lv_area_t *area, uint8_t *pixels)
{
    (void)area;
    (void)pixels;
    lv_display_flush_ready(display);
}

/* Headless visual smoke test. This path never opens DRM, input, or PCM. */
int snapshot(const char *page_name, const char *path)
{
    sonix_app_t app = {0};
    current_app = &app;
    app.platform.width = 360;
    app.platform.height = 640;
    app.shown_mode = -1;
    app.playlist_pick_track = SIZE_MAX;
    app.state_cfg.vis_delay_ms = -1;
    lv_init();
    lv_display_t *display = lv_display_create(360, 640);
    if (!display)
        return 1;
    app.platform.display = display;
    uint8_t *frame = calloc(360u * 640u, 2);
    if (!frame)
        return 1;
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_flush_cb(display, snapshot_flush);
    lv_display_set_buffers(display, frame, NULL, 360u * 640u * 2u,
                           LV_DISPLAY_RENDER_MODE_DIRECT);
    const char *font_path = resolve_font_path();
    app.font_mini = lv_freetype_font_create(font_path,
        LV_FREETYPE_FONT_RENDER_MODE_BITMAP, 14, LV_FREETYPE_FONT_STYLE_NORMAL);
    app.font_small = lv_freetype_font_create(font_path,
        LV_FREETYPE_FONT_RENDER_MODE_BITMAP, 16, LV_FREETYPE_FONT_STYLE_NORMAL);
    app.font_body = lv_freetype_font_create(font_path,
        LV_FREETYPE_FONT_RENDER_MODE_BITMAP, 18, LV_FREETYPE_FONT_STYLE_NORMAL);
    app.font_large = lv_freetype_font_create(font_path,
        LV_FREETYPE_FONT_RENDER_MODE_BITMAP, 26, LV_FREETYPE_FONT_STYLE_NORMAL);
    if (!app.font_mini || !app.font_small || !app.font_body || !app.font_large) {
        fprintf(stderr, "snapshot: cannot load font %s\n", font_path);
        return 1;
    }
    music_audio_init(&app.audio, PLAY_MODE_REPEAT_ALL);
    atomic_store(&app.audio.volume, INITIAL_VOLUME);
    app.cover_visible = true;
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
    app.toast = label(lv_layer_top(), app.font_body, 0xffffff,
                      20, 330, 320, 45, "");
    lv_obj_add_flag(app.toast, LV_OBJ_FLAG_HIDDEN);
    static const char *const names[] = {
        "/sd/music/Aimer/Brave Shine.flac",
        "/sd/music/YOASOBI/Idol - Extended Mix Version.flac",
        "/sd/music/Kenshi Yonezu/Lemon.mp3",
        "/sd/music/Official HIGE DANdism/Pretender.ogg",
        "/sd/music/King Gnu/Hakujitsu.wav",
        "/sd/music/LiSA/Gurenge.flac",
        "/sd/music/Ado/New Genesis.mp3",
        "/sd/music/Vaundy/Odoriko.flac",
        "/sd/music/Yorushika/Say It.mp3",
        "/sd/music/Fujii Kaze/Shinunoga E-Wa.flac",
        "/sd/music/Eve/Kaikai Kitan.mp3",
        "/sd/music/ZUTOMAYO/Study Me.flac",
    };
    static const char *const titles[] = {
        "Brave Shine",
        "Idol - Long Extended Mix Version (Special Edition)",
        "Lemon",
        "Pretender",
        "Hakujitsu",
        "Gurenge",
        "New Genesis",
        "Odoriko",
        "Say It",
        "Shinunoga E-Wa",
        "Kaikai Kitan",
        "Study Me",
    };
    const char *snap_state_dir = getenv("SONIX_SNAP_STATE_DIR");
    if (snap_state_dir && snap_state_dir[0]) {
        sonix_state_init(&app.state_cfg, snap_state_dir);
        sonix_state_load(&app.state_cfg);
    }
    const char *snap_db = getenv("SONIX_SNAP_DB");
    if (!load_real_snapshot_library(&app, snap_db)) {
        app.library.count = sizeof(names) / sizeof(names[0]);
        app.library.tracks = calloc(app.library.count, sizeof(*app.library.tracks));
        app.library.tags = calloc(app.library.count, sizeof(*app.library.tags));
        for (size_t i = 0; i < app.library.count; ++i) {
            app.library.tracks[i] = strdup(names[i]);
            snprintf(app.library.tags[i].title, sizeof(app.library.tags[i].title), "%s", titles[i]);
            snprintf(app.library.tags[i].artist, sizeof(app.library.tags[i].artist), "示例艺人");
            snprintf(app.library.tags[i].album, sizeof(app.library.tags[i].album), "示例专辑");
            app.library.tags[i].has_tags = true;
        }
        sonix_state_toggle_fav(&app.state_cfg, names[0]);
    }
    music_filter_all(&app.library, &app.items);
    app.list_mode = LIST_ALL;
    update_list(&app);
    bool snap_category_flow = !strcmp(page_name, "category-flow");
    bool snap_settings_flow = !strcmp(page_name, "settings-flow");
    bool snap_scan_modal = !strcmp(page_name, "scan-modal");
    bool snap_rescan_root = !strcmp(page_name, "rescan-root");
    bool snap_queue_flow = !strcmp(page_name, "queue-flow");
    bool snap_album_order = !strcmp(page_name, "album-order");
    bool snap_most_played = !strcmp(page_name, "most-played");
    bool snap_groups_album = !strcmp(page_name, "groups-album");
    bool snap_album_tracks = !strcmp(page_name, "album-tracks");
    bool snap_context_menu = !strcmp(page_name, "context-menu");
    bool snap_quick_menu = !strcmp(page_name, "quick-menu");
    bool snap_quick_flow = !strcmp(page_name, "quick-flow");
    bool snap_indicator_hold = !strcmp(page_name, "indicator-hold");
    bool snap_indicator_done = !strcmp(page_name, "indicator-done");
    bool snap_indicator_fade = !strcmp(page_name, "indicator-fade");
    bool snap_indicator_volume = !strcmp(page_name, "indicator-volume");
    bool snap_indicator_short = !strcmp(page_name, "indicator-short");
    bool snap_search_flow = !strcmp(page_name, "search-flow");
    bool snap_search_pending = !strcmp(page_name, "search-pending");
    bool snap_search_no_match = !strcmp(page_name, "search-no-match");
    bool snap_search_menu = !strcmp(page_name, "search-menu");
    bool snap_search_results = !strcmp(page_name, "search-results");
    bool snap_search_draft_hidden = !strcmp(page_name, "search-draft-hidden");
    bool snap_search_menu_list = !strcmp(page_name, "search-menu-list");
    if (!strcmp(page_name, "category") || snap_category_flow) {
        app.list_mode = LIST_CATEGORIES;
        update_list(&app);
    } else if (!strcmp(page_name, "settings") || snap_scan_modal) {
        app.list_mode = LIST_SETTINGS;
        update_list(&app);
    }
    lv_label_set_text_fmt(app.home_status, "%zu 首歌曲", app.library.count);
    bool snap_ab = !strcmp(page_name,"ab-editor");
    bool snap_cue = !strcmp(page_name,"cue-markers");
    bool snap_cue_single = !strcmp(page_name,"cue-single");
    bool snap_rec_player=!strcmp(page_name,"recorder-player");
    bool snap_rec_menu=!strcmp(page_name,"recorder-play-menu");
    bool snap_rec_edit=!strcmp(page_name,"recorder-marker-edit");
    bool snap_rec=snap_rec_player || snap_rec_menu || snap_rec_edit;
    bool snap_tools = !strcmp(page_name, "tools-flow");
    bool snap_more = !strcmp(page_name, "more") || snap_tools;
    bool snap_lyrics = !strcmp(page_name, "lyrics-cache");
    bool snap_lyrics_labels = !strcmp(page_name, "lyrics-labels");
    bool snap_auto_next = !strcmp(page_name, "auto-next-list");
    bool snap_context = !strcmp(page_name, "context-list");
    page_t page = (!strcmp(page_name, "tracks") || snap_auto_next || snap_context ||
                   snap_context_menu || snap_queue_flow || snap_most_played ||
                   snap_groups_album || snap_album_tracks ||
                   !strcmp(page_name, "settings") || snap_scan_modal ||
                   !strcmp(page_name, "category") || snap_category_flow) ? PAGE_LIST :
                   (!strcmp(page_name, "search") || snap_search_flow || snap_search_pending ||
                    snap_search_no_match ||
                   snap_search_menu || snap_search_results) ? PAGE_SEARCH :
                  (snap_search_draft_hidden || snap_search_menu_list) ? PAGE_SEARCH :
                  !strcmp(page_name, "details") ? PAGE_DETAILS :
                  (!strcmp(page_name, "player") || snap_ab || snap_cue || snap_cue_single || snap_rec || snap_more || snap_quick_menu ||
                   snap_quick_flow || snap_indicator_hold || snap_indicator_done ||
                   snap_indicator_fade || snap_indicator_volume ||
                   snap_indicator_short || snap_lyrics || snap_lyrics_labels) ? PAGE_PLAYER : PAGE_HOME;
    if (page == PAGE_DETAILS) {
        sonix_tags_t t = {.year = 2026, .track_number = 1, .has_rg = true, .rg_gain_db = -6.5f, .rg_peak = 0.95f};
        snprintf(t.title, sizeof(t.title), "示例歌曲");
        snprintf(t.artist, sizeof(t.artist), "示例艺人");
        snprintf(t.album, sizeof(t.album), "示例专辑");
        snprintf(t.genre, sizeof(t.genre), "Anime");
        populate_details(&app, "/sd/music/Anime/01 - 示例歌曲.flac", &t, 225);
    }
    if (page == PAGE_SEARCH) {
        music_index_list_close(&app.items);
        music_filter_search_scope(&app.library, app.search_query,
                                  app.search_scope, &app.items);
        app.list_mode = LIST_SEARCH;
        update_list(&app);
    }
    show_page(&app, page);
    if (page == PAGE_LIST) {
        char mini_txt[160], cur_title[96];
        music_display_title(app.library.tracks[0], &app.library.tags[0],
                            cur_title, sizeof(cur_title));
        snprintf(mini_txt, sizeof(mini_txt), "正在播放 · %s", cur_title);
        lv_label_set_text(app.list_mini_label, mini_txt);
        lv_obj_remove_flag(app.list_mini, LV_OBJ_FLAG_HIDDEN);
    }
    bool navigation_ok = strcmp(page_name, "tracks") != 0 ||
                         (!strcmp(lv_label_get_text(app.list_idx_lbl), "#01") &&
                          strstr(lv_label_get_text(app.list_info_meta), "FLAC") != NULL);
    if (snap_scan_modal) {
        atomic_store(&app.library.scanning, false);
        atomic_store(&app.library.indexing, true);
        atomic_store(&app.library.scan_stage, LIB_STAGE_INDEX_TAGS);
        atomic_store(&app.library.scan_total, (unsigned)app.library.count);
        atomic_store(&app.library.scan_done,
                     app.library.count > 10u ? 42u : (unsigned)app.library.count);
        snprintf(app.library.scan_msg, sizeof(app.library.scan_msg),
                 "[2/4] %u/%zu: %.40s",
                 app.library.count > 10u ? 42u : (unsigned)app.library.count,
                 app.library.count,
                 app.library.count ? music_basename(app.library.tracks[0]) : "track.flac");
        snprintf(app.scan_log_lines[1], sizeof(app.scan_log_lines[1]),
                 "[1/4] 发现(%zu): 扫描目录完成", app.library.count);
        snprintf(app.scan_log_lines[2], sizeof(app.scan_log_lines[2]),
                 "[2/4] 解析音频标签与索引...");
        atomic_store(&app.library.scan_seq, 1u);
        open_scan_modal(&app, false);
        navigation_ok = app.scan_modal_open &&
                        !lv_obj_has_flag(app.scan_overlay, LV_OBJ_FLAG_HIDDEN) &&
                        !strcmp(lv_label_get_text(app.scan_btn_lbl), "取消");
    }
    if (snap_most_played) {
        if (!app.state_cfg.count_len) {
            for (unsigned c = 0; c < 12u; ++c)
                sonix_state_inc_playcount(&app.state_cfg, app.library.tracks[0]);
            for (unsigned c = 0; c < 5u; ++c)
                sonix_state_inc_playcount(&app.state_cfg, app.library.tracks[1]);
        }
        open_most_played(&app);
        navigation_ok = app.page == PAGE_LIST &&
                        app.list_mode == LIST_MOST_PLAYED &&
                        app.items.count > 0 &&
                        !lv_obj_has_flag(app.list_scope_lbl, LV_OBJ_FLAG_HIDDEN) &&
                        !strncmp(lv_label_get_text(app.list_scope_lbl), "已播放 ", 9) &&
                        !strncmp(lv_label_get_text(app.list_status), "共 ", 3) &&
                        strstr(lv_label_get_text(app.list_info_meta), "已播放") == NULL;
    }
    if (snap_groups_album) {
        open_groups(&app, MUSIC_GROUP_ALBUM, group_kind_title(MUSIC_GROUP_ALBUM));
        navigation_ok = app.page == PAGE_LIST &&
                        app.list_mode == LIST_GROUPS &&
                        app.groups.count > 0 &&
                        !strcmp(lv_label_get_text(app.list_scope_lbl), "专辑");
    }
    if (snap_album_tracks) {
        music_group_list_t grp = {0};
        const char *pick = "示例专辑";
        if (music_groups_build(&app.library, MUSIC_GROUP_ALBUM, &grp) && grp.count > 0) {
            size_t best_i = 0;
            for (size_t gi = 0; gi < grp.count; ++gi) {
                if (grp.entries[gi].track_count >= 2 &&
                    strcmp(grp.entries[gi].name, "未知专辑") != 0) {
                    best_i = gi;
                    break;
                }
            }
            pick = grp.entries[best_i].name;
        }
        open_group_tracks(&app, MUSIC_GROUP_ALBUM, pick);
        navigation_ok = app.page == PAGE_LIST &&
                        app.list_mode == LIST_GROUP_TRACKS &&
                        app.items.count > 0 &&
                        !strncmp(lv_label_get_text(app.list_status), "共 ", 3);
        music_groups_close(&grp);
    }
    if (snap_indicator_hold || snap_indicator_done || snap_indicator_fade) {
        const char *short_action, *long_action;
        uint32_t hold_ms;
        hal_input_event_t press = {.key = HAL_KEY_4, .pressed = true};
        hal_input_event_t release = {.key = HAL_KEY_4, .pressed = false};
        key_indicator_actions(&app, HAL_KEY_4, &short_action, &long_action, &hold_ms);
        epass_key_indicator_event(&app.key_indicator, &press,
                                  short_action, long_action, hold_ms);
        epass_key_indicator_set_stage2(&app.key_indicator, "快捷跳转", QUICK_HOLD_MS);
        lv_tick_inc(snap_indicator_hold ? BACK_HOLD_MS / 2 : QUICK_HOLD_MS + 1);
        epass_key_indicator_tick(&app.key_indicator);
        unsigned progress = (unsigned)lv_arc_get_value(app.key_indicator.ring);
        navigation_ok = app.key_indicator.visible &&
                        !strcmp(lv_label_get_text(app.key_indicator.key_label), "4") &&
                        (snap_indicator_hold ? (progress >= 45 && progress <= 55 &&
                            !app.key_indicator.long_shown) :
                            (progress == 100 && app.key_indicator.long_shown &&
                             app.key_indicator.stage2_shown &&
                             !strcmp(lv_label_get_text(app.key_indicator.action_label),
                                     "快捷跳转")));
        if (snap_indicator_fade) {
            epass_key_indicator_event(&app.key_indicator, &release,
                                      short_action, long_action, hold_ms);
            lv_tick_inc(200);
            epass_key_indicator_tick(&app.key_indicator);
            lv_opa_t opacity = lv_obj_get_style_opa(app.key_indicator.root, 0);
            navigation_ok = navigation_ok && opacity > 80 && opacity < 180;
        }
    }
    if (snap_indicator_volume || snap_indicator_short) {
        hal_key_t key = snap_indicator_volume ? HAL_KEY_4 : HAL_KEY_1;
        const char *short_action, *long_action;
        uint32_t hold_ms;
        hal_input_event_t press = {.key = key, .pressed = true};
        key_indicator_actions(&app, key, &short_action, &long_action, &hold_ms);
        epass_key_indicator_event(&app.key_indicator, &press,
                                  short_action, long_action, hold_ms);
        if (snap_indicator_volume) {
            lv_tick_inc(BACK_HOLD_MS + 1);
            epass_key_indicator_tick(&app.key_indicator);
        }
        navigation_ok = app.key_indicator.visible &&
                        !strcmp(lv_label_get_text(app.key_indicator.key_label),
                                snap_indicator_volume ? "4" : "1") &&
                        !strcmp(lv_label_get_text(app.key_indicator.action_label),
                                snap_indicator_volume ? "调整音量" : "上一项") &&
                        lv_arc_get_value(app.key_indicator.ring) ==
                            (snap_indicator_volume ? 100 : 0);
    }
    if (snap_quick_menu || snap_quick_flow) {
        snprintf(app.audio.active_path, sizeof(app.audio.active_path), "%s", names[0]);
        navigation_ok = music_audio_enqueue(&app.audio, names[0], false);
        hal_input_event_t press = {.key = HAL_KEY_3, .pressed = true};
        hal_input_event_t release = {.key = HAL_KEY_3, .pressed = false};
        epass_nav_handle_hal_event(&app.nav, &press);
        lv_tick_inc(ENTER_HOLD_MS + 1);
        epass_nav_tick(&app.nav);
        epass_nav_handle_hal_event(&app.nav, &release);
        navigation_ok = navigation_ok && app.popup_kind == MENU_MORE && !app.more_quick &&
                        !strcmp(lv_label_get_text(app.popup_labels[0]), "封面: 开");
    }
    if (snap_quick_flow) {
        back(&app);
        navigation_ok = navigation_ok && app.page == PAGE_PLAYER && app.popup_kind == MENU_NONE;

        long_context(&app);
        navigation_ok = navigation_ok && app.popup_kind == MENU_MORE;
        back(&app);

        open_active_queue(&app);
        app.quick_return_player = true;
        navigation_ok = navigation_ok && app.page == PAGE_LIST &&
                        app.list_mode == LIST_QUEUE && app.quick_return_player &&
                        app.items.count == 1;
        back(&app);
        navigation_ok = navigation_ok && app.page == PAGE_PLAYER &&
                        !app.quick_return_player;

        open_current_group(&app, MUSIC_GROUP_ALBUM);
        app.quick_return_player = true;
        navigation_ok = navigation_ok && app.page == PAGE_LIST &&
                        app.list_mode == LIST_GROUP_TRACKS &&
                        app.group_kind == MUSIC_GROUP_ALBUM && app.quick_return_player;
        back(&app);
        navigation_ok = navigation_ok && app.page == PAGE_PLAYER;

        open_current_group(&app, MUSIC_GROUP_ARTIST);
        app.quick_return_player = true;
        navigation_ok = navigation_ok && app.page == PAGE_LIST &&
                        app.group_kind == MUSIC_GROUP_ARTIST && app.quick_return_player;
        back(&app);
        navigation_ok = navigation_ok && app.page == PAGE_PLAYER;

        open_favs(&app);
        app.quick_return_player = true;
        navigation_ok = navigation_ok && app.page == PAGE_LIST &&
                        app.list_mode == LIST_FAVS && app.quick_return_player;
        back(&app);
        navigation_ok = navigation_ok && app.page == PAGE_PLAYER;

        open_all_tracks(&app);
        app.quick_return_player = true;
        navigation_ok = navigation_ok && app.page == PAGE_LIST &&
                        app.list_mode == LIST_ALL && app.quick_return_player;
        back(&app);
        navigation_ok = navigation_ok && app.page == PAGE_PLAYER;

        open_active_queue(&app);
        app.audio.active = true;
        open_player_cb(NULL);
        app.audio.active = false;
        navigation_ok = navigation_ok && app.page == PAGE_PLAYER &&
                        !app.quick_return_player;
        back(&app);
        navigation_ok = navigation_ok && app.page == PAGE_LIST;
        back(&app);
        navigation_ok = navigation_ok && app.page == PAGE_HOME;
        show_page(&app, PAGE_PLAYER);

        open_active_queue(&app);
        app.quick_return_player = true;
        app.audio.active = true;
        atomic_store(&app.audio.running, true);
        atomic_store(&app.audio.current_track, 0);
        app.user_enter_dispatch = true;
        lv_obj_send_event(app.list_rows[0], LV_EVENT_CLICKED, NULL);
        app.user_enter_dispatch = false;
        navigation_ok = navigation_ok && app.page == PAGE_PLAYER &&
                        !app.quick_return_player && app.player_return == PAGE_LIST;
        app.audio.active = false;
        atomic_store(&app.audio.running, false);
        back(&app);
        navigation_ok = navigation_ok && app.page == PAGE_LIST;
        back(&app);
        navigation_ok = navigation_ok && app.page == PAGE_HOME;
        show_page(&app, PAGE_PLAYER);
    }
    if (snap_album_order) {
        app.library.tags[0].disc_number = 1;
        app.library.tags[0].track_number = 3;
        app.library.tags[1].disc_number = 1;
        app.library.tags[1].track_number = 1;
        app.library.tags[2].disc_number = 2;
        app.library.tags[2].track_number = 1;
        music_index_list_t album = {0};
        navigation_ok = music_filter_group(&app.library, MUSIC_GROUP_ALBUM,
                                            "示例专辑", &album) && album.count == 12 &&
                        album.indices[0] == 1 && album.indices[1] == 0 &&
                        album.indices[2] == 2;
        music_index_list_close(&album);
    }
    if (snap_queue_flow) {
        navigation_ok = music_audio_enqueue(&app.audio, names[0], false) &&
                        music_audio_enqueue(&app.audio, names[1], false);
        app.audio.active = true;
        atomic_store(&app.audio.running, true);
        atomic_store(&app.audio.current_track, 0);
        app.audio.order_pos = 0;
        navigation_ok = navigation_ok && music_audio_enqueue(&app.audio, names[2], true);
        navigation_ok = navigation_ok && app.audio.queue_count == 3 &&
                        app.audio.play_order[0] == 0 && app.audio.play_order[1] == 2 &&
                        app.audio.play_order[2] == 1 && app.audio.priority_next == 2;
        music_audio_set_mode(&app.audio, PLAY_MODE_SHUFFLE);
        music_audio_set_mode(&app.audio, PLAY_MODE_NORMAL);
        navigation_ok = navigation_ok && app.audio.play_order[0] == 0 &&
                        app.audio.play_order[1] == 2 && app.audio.play_order[2] == 1 &&
                        app.audio.priority_next == 2;
        app.audio.active = false;
        atomic_store(&app.audio.running, false);
        open_active_queue(&app);
        navigation_ok = navigation_ok && app.items.count == 3 &&
                        app.items.indices[1] == 2 && app.queue_slots[1] == 1;
        app.audio.active = true;
        atomic_store(&app.audio.running, true);
        navigation_ok = navigation_ok && !music_audio_move_order_pos(&app.audio, 0, 1);
        lv_group_focus_obj(app.list_rows[1]);
        set_list_focus(&app, 1);
        long_context(&app);
        navigation_ok = navigation_ok && app.popup_kind == MENU_CONTEXT;
        app.user_enter_dispatch = true;
        lv_obj_send_event(app.popup_btns[3], LV_EVENT_CLICKED, NULL);
        app.user_enter_dispatch = false;
        app.audio.active = false;
        atomic_store(&app.audio.running, false);
        navigation_ok = navigation_ok && app.page == PAGE_LIST &&
                        app.audio.queue_count == 3 && app.items.count == 3 &&
                        app.audio.play_order[1] == 1 && app.audio.play_order[2] == 2 &&
                        app.context_focus_row == 2;
    }
    if (snap_auto_next) {
        /* The audio worker changes tracks without a user Enter event. */
        app.audio.active = true;
        snprintf(app.audio.active_path, sizeof(app.audio.active_path), "%s", names[1]);
        atomic_store(&app.audio.track_seq, 2);
        lv_obj_send_event(app.list_mini, LV_EVENT_CLICKED, NULL);
        navigation_ok = app.page == PAGE_LIST &&
                        !lv_obj_has_flag(app.tracks, LV_OBJ_FLAG_HIDDEN);
        app.user_enter_dispatch = true;
        lv_obj_send_event(app.list_mini, LV_EVENT_CLICKED, NULL);
        navigation_ok = navigation_ok && app.page == PAGE_PLAYER;
        app.user_enter_dispatch = false;
        app.audio.active = false;
        show_page(&app, PAGE_LIST);
    }
    if (snap_context) {
        lv_group_focus_obj(app.list_rows[2]);
        set_list_focus(&app, 2);
        hal_input_event_t k3_press = {.key = HAL_KEY_3, .pressed = true};
        hal_input_event_t k3_release = {.key = HAL_KEY_3, .pressed = false};
        hal_input_event_t k4_press = {.key = HAL_KEY_4, .pressed = true};
        hal_input_event_t k4_release = {.key = HAL_KEY_4, .pressed = false};
        epass_nav_handle_hal_event(&app.nav, &k3_press);
        lv_tick_inc(ENTER_HOLD_MS + 1);
        epass_nav_tick(&app.nav);
        epass_nav_handle_hal_event(&app.nav, &k3_release);
        navigation_ok = app.popup_kind == MENU_CONTEXT &&
                        !lv_obj_has_flag(app.popup_overlay, LV_OBJ_FLAG_HIDDEN);
        app.user_enter_dispatch = true;
        lv_obj_send_event(app.popup_btns[0], LV_EVENT_CLICKED, NULL);
        app.user_enter_dispatch = false;
        navigation_ok = navigation_ok && app.page == PAGE_DETAILS &&
                        app.details_return == PAGE_LIST;
        epass_nav_handle_hal_event(&app.nav, &k4_press);
        epass_nav_handle_hal_event(&app.nav, &k4_release);
        navigation_ok = navigation_ok && app.page == PAGE_LIST &&
                        lv_group_get_focused(app.nav.group) == app.list_rows[2];
    }
    if (snap_context_menu) {
        lv_group_focus_obj(app.list_rows[2]);
        set_list_focus(&app, 2);
        long_context(&app);
        if (!app.context_is_node && app.context_path[0] &&
            sonix_cover_load(app.context_path, sx(&app, 216), &app.ctx_cover) &&
            app.ctx_cover.valid) {
            lv_image_set_src(app.popup_thumb_img, &app.ctx_cover.dsc);
            lv_obj_remove_flag(app.popup_thumb_img, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(app.popup_thumb_icon, LV_OBJ_FLAG_HIDDEN);
        }
        navigation_ok = navigation_ok && app.popup_kind == MENU_CONTEXT &&
                        lv_obj_get_width(app.popup_thumb_box) == 216 &&
                        lv_obj_get_height(app.popup_thumb_box) == 216;
    }
    if (snap_category_flow) {
        app.user_enter_dispatch = true;
        lv_obj_send_event(app.list_rows[0], LV_EVENT_CLICKED, NULL);
        app.user_enter_dispatch = false;
        navigation_ok = navigation_ok && app.page == PAGE_LIST &&
                        app.list_mode == LIST_GROUPS;
        back(&app);
        navigation_ok = navigation_ok && app.page == PAGE_LIST &&
                        app.list_mode == LIST_CATEGORIES;
        back(&app);
        navigation_ok = navigation_ok && app.page == PAGE_HOME;
    }
    if (snap_settings_flow) {
        lv_obj_send_event(app.home_tiles[7], LV_EVENT_CLICKED, NULL);
        navigation_ok = navigation_ok && app.page == PAGE_LIST && app.list_mode == LIST_SETTINGS &&
                        !strcmp(lv_label_get_text(app.list_values[6]), "自动") &&
                        !strcmp(lv_label_get_text(app.list_values[8]), ">") &&
                        lv_obj_get_style_border_width(app.list_rows[0], 0) == 0 &&
                        lv_obj_get_style_border_width(app.list_rows[8], 0) == 0;
        app.user_enter_dispatch = true;
        lv_obj_send_event(app.list_rows[1], LV_EVENT_CLICKED, NULL);
        setting_edit_step(&app, 1, false);
        setting_edit_close(&app, true);
        lv_obj_send_event(app.list_rows[2], LV_EVENT_CLICKED, NULL);
        setting_edit_step(&app, 1, false);
        setting_edit_close(&app, true);
        lv_obj_send_event(app.list_rows[7], LV_EVENT_CLICKED, NULL);
        setting_edit_step(&app, 1, true);
        setting_edit_close(&app, true);
        navigation_ok = navigation_ok &&
                        sonix_sleep_timer_is_track_end(&app.sleep_timer) &&
                        atomic_load(&app.audio.stop_after_current);
        lv_obj_send_event(app.list_rows[7], LV_EVENT_CLICKED, NULL);
        setting_edit_step(&app, 1, true);
        setting_edit_close(&app, true);
        app.user_enter_dispatch = false;
        navigation_ok = navigation_ok && app.state_cfg.play_mode == PLAY_MODE_REPEAT_ONE &&
                        app.state_cfg.force_16bit &&
                        sonix_sleep_timer_remaining(&app.sleep_timer, now_ms()) == 15 &&
                        !atomic_load(&app.audio.stop_after_current);
        /* Verify scan-cancel confirmation dialog and standard settings row style. */
        atomic_store(&app.library.scanning, true);
        atomic_store(&app.library.scan_stage, LIB_STAGE_INDEX_TAGS);
        open_scan_modal(&app, false);
        navigation_ok = navigation_ok && app.scan_modal_open && !app.scan_blocking;
        back(&app);
        navigation_ok = navigation_ok && app.exit_open && app.exit_is_scan_cancel;
        lv_obj_send_event(app.exit_btns[0], LV_EVENT_CLICKED, NULL);
        navigation_ok = navigation_ok && !app.exit_open && app.scan_modal_open;
        lv_obj_send_event(app.scan_btn, LV_EVENT_CLICKED, NULL);
        navigation_ok = navigation_ok && app.exit_open && app.exit_is_scan_cancel;
        lv_obj_send_event(app.exit_btns[1], LV_EVENT_CLICKED, NULL);
        navigation_ok = navigation_ok && !app.exit_open && !app.scan_modal_open &&
                        app.list_mode == LIST_SETTINGS;
        open_all_tracks(&app);
        navigation_ok = navigation_ok && app.list_mode == LIST_ALL &&
                        lv_obj_get_style_border_width(app.list_rows[8], 0) == 0;
        open_settings(&app);
        back(&app);
        navigation_ok = navigation_ok && app.page == PAGE_HOME &&
                        lv_group_get_focused(app.nav.group) == app.home_tiles[7];
    }
    if (page == PAGE_SEARCH)
        update_search_header(&app);
    if (snap_search_pending || snap_search_no_match || snap_search_menu || snap_search_results ||
        snap_search_draft_hidden || snap_search_menu_list) {
        const char *custom_q = getenv("SONIX_SNAP_QUERY");
        snprintf(app.search_query, sizeof(app.search_query), "%s",
                 snap_search_no_match ? "ZZZZZ" :
                 (custom_q ? custom_q : "IDOL"));
        music_index_list_close(&app.items);
        music_filter_search_scope(&app.library, app.search_query,
                                  app.search_scope, &app.items);
        update_list(&app);
        update_search_header(&app);
        if (snap_search_no_match)
            navigation_ok = navigation_ok &&
                            app.items.count == 0 &&
                            lv_label_get_text(app.list_info_title)[0] == '\0' &&
                            lv_label_get_text(app.list_info_meta)[0] == '\0' &&
                            !lv_obj_has_flag(app.list_scope_lbl, LV_OBJ_FLAG_HIDDEN);
        if (snap_search_pending) {
            lv_group_focus_obj(app.search_close_btn);
            navigation_ok = navigation_ok &&
                            app.items.count > 0 &&
                            strstr(lv_label_get_text(app.list_page), "实时") == NULL &&
                            !strcmp(lv_label_get_text(app.list_scope_lbl), "全部") &&
                            lv_group_get_focused(app.nav.group) == app.search_close_btn &&
                            lv_obj_has_state(app.search_close_btn, LV_STATE_FOCUSED);
        }
        if (snap_search_menu)
            lv_obj_send_event(app.search_scope_btn, LV_EVENT_CLICKED, NULL);
        if (snap_search_results) {
            lv_obj_send_event(app.search_close_btn, LV_EVENT_CLICKED, NULL);
            lv_obj_remove_flag(app.list_mini, LV_OBJ_FLAG_HIDDEN);
        }
        if (snap_search_draft_hidden)
            back(&app);
        if (snap_search_menu_list) {
            lv_obj_send_event(app.search_close_btn, LV_EVENT_CLICKED, NULL);
            long_context(&app);
        }
    }
    if (snap_search_flow) {
        uint32_t press_ms = now_ms();
        hal_input_event_t down = {.key = HAL_KEY_2, .pressed = true};
        hal_input_event_t up = {.key = HAL_KEY_2, .pressed = false};
        /* Deferred short-press: pressing does not step right; holding steps by 10 every 500ms. */
        cursor_handle_key(&app, &down, press_ms);
        navigation_ok = navigation_ok && app.search_focus_idx == 0u;
        cursor_poll(&app, press_ms + EPASS_ADJUST_HOLD_MS);
        navigation_ok = navigation_ok && app.search_focus_idx == 10u;
        cursor_poll(&app, press_ms + EPASS_ADJUST_HOLD_MS + 499u);
        navigation_ok = navigation_ok && app.search_focus_idx == 10u;
        cursor_poll(&app, press_ms + EPASS_ADJUST_HOLD_MS + 500u);
        navigation_ok = navigation_ok && app.search_focus_idx == 20u;
        cursor_handle_key(&app, &up, press_ms + EPASS_ADJUST_HOLD_MS + 501u);
        navigation_ok = navigation_ok && app.search_focus_idx == 20u;

        /* Short tap steps right by 1. */
        cursor_handle_key(&app, &down, press_ms + 1200u);
        cursor_handle_key(&app, &up, press_ms + 1280u);
        navigation_ok = navigation_ok && app.search_focus_idx == 21u;

        /* Live search updates app.items immediately as keys are typed; list_page shows paging only. */
        lv_obj_send_event(app.search_keys[0], LV_EVENT_CLICKED, NULL);
        navigation_ok = navigation_ok && !strcmp(app.search_query, "A") &&
                        strstr(lv_label_get_text(app.list_page), "实时") == NULL &&
                        app.items.count > 0 && app.items.count < app.library.count;

        /* Long KEY3 in keyboard opens 5-item menu; clear/bksp/scope stay in menu & keyboard. */
        long_context(&app);
        navigation_ok = navigation_ok && app.popup_kind == MENU_SEARCH;
        lv_obj_send_event(app.popup_btns[2], LV_EVENT_CLICKED, NULL);
        navigation_ok = navigation_ok && app.popup_kind == MENU_SEARCH &&
                        app.search_scope == MUSIC_SEARCH_TITLE &&
                        !strcmp(lv_label_get_text(app.list_scope_lbl), "歌曲");
        lv_obj_send_event(app.popup_btns[1], LV_EVENT_CLICKED, NULL);
        navigation_ok = navigation_ok && app.popup_kind == MENU_SEARCH &&
                        app.search_query[0] == '\0' &&
                        app.items.count == app.library.count &&
                        !strcmp(lv_label_get_text(app.list_page), "1 / 2");

        /* KEY4 closes menu while keeping keyboard open; re-typing and using clear stays in menu. */
        back(&app);
        navigation_ok = navigation_ok && app.popup_kind == MENU_NONE && app.page == PAGE_SEARCH;
        lv_obj_send_event(app.search_keys[0], LV_EVENT_CLICKED, NULL);
        lv_obj_send_event(app.search_scope_btn, LV_EVENT_CLICKED, NULL);
        navigation_ok = navigation_ok && app.popup_kind == MENU_SEARCH && !strcmp(app.search_query, "A");
        lv_obj_send_event(app.popup_btns[0], LV_EVENT_CLICKED, NULL);
        navigation_ok = navigation_ok && app.popup_kind == MENU_SEARCH && app.search_query[0] == '\0';
        /* "返回键盘" closes menu ONLY, keeping keyboard active. */
        lv_obj_send_event(app.popup_btns[3], LV_EVENT_CLICKED, NULL);
        navigation_ok = navigation_ok && app.popup_kind == MENU_NONE && app.page == PAGE_SEARCH;

        /* Type "A" again, then choose "关闭键盘" (choice 4) to close menu & keyboard to results. */
        lv_obj_send_event(app.search_keys[0], LV_EVENT_CLICKED, NULL);
        lv_obj_send_event(app.search_scope_btn, LV_EVENT_CLICKED, NULL);
        lv_obj_send_event(app.popup_btns[4], LV_EVENT_CLICKED, NULL);
        navigation_ok = navigation_ok && app.popup_kind == MENU_NONE &&
                        !strcmp(app.search_query, "A") &&
                        app.search_scope == MUSIC_SEARCH_TITLE &&
                        app.page == PAGE_LIST &&
                        app.list_mode == LIST_SEARCH && app.items.count > 0;

        /* In search results list, long KEY3 opens track right-click context menu. */
        long_context(&app);
        navigation_ok = navigation_ok && app.popup_kind == MENU_CONTEXT;
        back(&app);
        navigation_ok = navigation_ok && app.popup_kind == MENU_NONE && app.page == PAGE_LIST;

        /* Quick menu in LIST_SEARCH puts "呼出搜索键盘" first (slot 0). */
        open_quick_menu(&app);
        navigation_ok = navigation_ok && app.popup_kind == MENU_QUICK &&
                        !strcmp(lv_label_get_text(app.popup_labels[0]), "呼出搜索键盘");
        lv_obj_send_event(app.popup_btns[0], LV_EVENT_CLICKED, NULL);
        navigation_ok = navigation_ok && app.popup_kind == MENU_NONE && app.page == PAGE_SEARCH &&
                        !strcmp(app.search_query, "A");

        lv_obj_send_event(app.search_close_btn, LV_EVENT_CLICKED, NULL);
        navigation_ok = navigation_ok && app.page == PAGE_LIST && !strcmp(app.search_query, "A");
        back(&app);
        navigation_ok = navigation_ok && app.page == PAGE_HOME;
    }
    if (page == PAGE_PLAYER) {
        update_repeat_icon(&app, PLAY_MODE_REPEAT_ALL);
        lv_label_set_text(app.player_title, "示例歌曲");
        lv_label_set_text(app.player_detail, "示例艺人 · 示例专辑");
        lv_label_set_text(app.player_time, "01:23");
        lv_label_set_text(app.player_total, "03:45");
        lv_bar_set_value(app.player_progress, 369, LV_ANIM_OFF);
        lv_label_set_text(app.player_status, "");
        if (snap_lyrics || snap_lyrics_labels) {
            lyrics_line_t lines[] = {
                {1000, "第一行 · First line"},
                {2000, "二行目 日本語の歌詞"},
                {3000, "第三行有一段特别长的歌词来验证自动换行 · A long lyric also wraps."},
                {4000, "Fourth line"},
                {5000, "第五行"},
                {6000, "次の行 · Next line"},
                {7000, "Last line"},
            };
            app.lyrics = (lyrics_t){.lines = lines, .count = 7, .synced = true};
            apply_vis_mode(&app, VIS_MODE_SPECTRUM);
            atomic_store(&app.audio.elapsed_ms, 3000);
            set_lyrics_overlay(&app, true, false);
            navigation_ok = navigation_ok && app.shown_lyric_line == 2 &&
                            !lv_obj_has_flag(app.lyrics_image, LV_OBJ_FLAG_HIDDEN);
            refresh_lyrics_view(&app, 3000, 0);
            refresh_lyrics_view(&app, 3000, 0);
            navigation_ok = navigation_ok && app.lyrics_prefetch_step == 2 &&
                            app.lyric_cache[3].masks[1] && app.lyric_cache[5].masks[0];
            refresh_lyrics_view(&app, 6000, 0);
            navigation_ok = navigation_ok && app.shown_lyric_line == 5 &&
                            !lv_obj_has_flag(app.lyrics_image, LV_OBJ_FLAG_HIDDEN);
            app.lyrics = (lyrics_t){0};
            reset_lyric_cache(&app);
            refresh_lyrics_view(&app, 3000, 0);
            navigation_ok = navigation_ok && lv_obj_has_flag(app.lyrics_image, LV_OBJ_FLAG_HIDDEN) &&
                            !strcmp(lv_label_get_text(app.lyrics_labels[2]), "暂无歌词");
            app.lyrics = (lyrics_t){.lines = lines, .count = 7, .synced = true};
            refresh_lyrics_view(&app, 3000, 0);
            navigation_ok = navigation_ok && !lv_obj_has_flag(app.lyrics_image, LV_OBJ_FLAG_HIDDEN);
            if (snap_lyrics_labels) {
                lv_obj_add_flag(app.lyrics_image, LV_OBJ_FLAG_HIDDEN);
                for (int i = 0; i < LYRICS_VIEW_LINES; ++i) {
                    lv_label_set_text(app.lyrics_labels[i], lines[i].text);
                    lv_obj_remove_flag(app.lyrics_labels[i], LV_OBJ_FLAG_HIDDEN);
                }
            }
            app.lyrics = (lyrics_t){0};
        }
        if (snap_rec) {
            app.recording_session=true;
            snprintf(app.state_cfg.dir,sizeof app.state_cfg.dir,"./recording-session-test");
            state_commit(&app,SONIX_PERSIST_CFG|SONIX_PERSIST_QUEUE|SONIX_PERSIST_COUNTS|SONIX_PERSIST_FAVS);
            navigation_ok = navigation_ok && access(app.state_cfg.dir,F_OK)!=0;
            app.audio.active=true;
            atomic_store(&app.audio.duration,149);
            atomic_store(&app.audio.segment_end_ms,149000);
            atomic_store(&app.audio.source_duration_ms,149000);
            atomic_store(&app.audio.elapsed_ms,42000);
            atomic_store(&app.audio.pause,true);
            atomic_store(&app.audio.ab_start_plus_one,0);
            atomic_store(&app.audio.ab_end_ms,0);
            app.cue=calloc(1,sizeof *app.cue);
            if (!app.cue) return 1;
            app.cue_full_view=true;app.cue->count=4;app.cue_chapter=1;
            app.cue_marks[0]=0;app.cue_marks[1]=34000;app.cue_marks[2]=71000;app.cue_marks[3]=123000;
            for (unsigned i=0;i<4;i++) {
                app.cue->tracks[i].number=i;
                app.cue_mark_numbers[i]=i;
                if (i) snprintf(app.cue->tracks[i].title,sizeof app.cue->tracks[i].title,"标记 %u",i);
                else strcpy(app.cue->tracks[i].title,"录音起点");
            }
            lv_label_set_text(app.player_title,"REC_0001.wav");
            lv_label_set_text(app.player_detail,"录音 · 48 kHz · 16 bit");
            lv_label_set_text(app.player_time,"00:42");
            lv_label_set_text(app.player_total,"02:29");
            lv_bar_set_value(app.player_progress,282,LV_ANIM_OFF);
            epass_timeline_marks(&app.timeline,app.cue_marks,app.cue_mark_numbers,4,-1);
            epass_timeline_update(&app.timeline,149000,0,false,false,false,0,0);
            if (snap_rec_menu || snap_rec_edit) {
                lv_obj_send_event(app.more_btn,LV_EVENT_CLICKED,NULL);
                navigation_ok= navigation_ok && app.popup_kind==MENU_RECORDING_TOOLS && app.popup_count==5;
            }
            if (snap_rec_edit) {
                lv_obj_send_event(app.popup_btns[1],LV_EVENT_CLICKED,NULL);
                navigation_ok= navigation_ok && app.popup_kind==MENU_CUE_MARKS;
                lv_obj_send_event(app.popup_btns[1],LV_EVENT_CLICKED,NULL);
                navigation_ok= navigation_ok && app.popup_kind==MENU_RECORD_MARK_EDIT;
                lv_obj_send_event(app.popup_btns[0],LV_EVENT_CLICKED,NULL);
                navigation_ok= navigation_ok && app.recording_cursor_edit && app.seek_editing;
            }
            app.audio.active=false;
        } else if (snap_ab || snap_cue || snap_cue_single) {
            app.audio.active=true;
            atomic_store(&app.audio.duration,232);
            atomic_store(&app.audio.elapsed_ms,85000);
            atomic_store(&app.audio.ab_start_plus_one,32501);
            atomic_store(&app.audio.ab_end_ms,172000);
            if (snap_ab) {
                lv_label_set_text(app.player_time,"01:25");
                lv_label_set_text(app.player_total,"03:52");
            }
            if (snap_cue || snap_cue_single) {
                app.cue=calloc(1,sizeof *app.cue);
                if (!app.cue) return 1;
                const char *fixture=getenv("SONIX_CUE_REAL");
                bool real=fixture && *fixture && epass_cue_read(fixture,app.cue);
                if (!real) {
                    app.cue->count=4;
                    for (unsigned i=0;i<4;i++) {
                        app.cue->tracks[i].number=i+1;
                        app.cue->tracks[i].frame=i*55u*75u;
                        snprintf(app.cue->tracks[i].title,sizeof app.cue->tracks[i].title,"Track %u",i+1);
                    }
                }
                app.cue_chapter=1;
                app.cue_full_view=true;
                app.cue_virtual=snap_cue_single;
                for (unsigned i=0;i<app.cue->count;i++) {
                    app.cue_marks[i]=epass_cue_ms(app.cue->tracks[i].frame);
                    app.cue_mark_numbers[i]=app.cue->tracks[i].number;
                }
                atomic_store(&app.audio.source_duration_ms,real ? 1144866 : 232000);
                if (snap_cue_single) {
                    atomic_store(&app.audio.segment_start_ms,app.cue_marks[1]);
                    atomic_store(&app.audio.segment_end_ms,app.cue_marks[2]);
                    atomic_store(&app.audio.duration,(app.cue_marks[2]-app.cue_marks[1]+999)/1000);
                    lv_label_set_text(app.player_title,app.cue->tracks[1].title);
                    lv_label_set_text(app.player_detail,"CUE · 02");
                    lv_label_set_text(app.player_time,"01:25");
                    lv_label_set_text(app.player_total,real ? "03:47" : "00:55");
                } else {
                    epass_timeline_marks(&app.timeline,app.cue_marks,app.cue_mark_numbers,app.cue->count,1);
                    epass_timeline_update(&app.timeline,real ? 1144866 : 232000,0,false,false,false,0,0);
                    lv_label_set_text(app.player_title,app.cue->tracks[1].title);
                    lv_label_set_text(app.player_detail,app.cue->title);
                    lv_label_set_text(app.player_time,real ? "04:52" : "01:25");
                    lv_label_set_text(app.player_total,real ? "19:05" : "03:52");
                    lv_bar_set_value(app.player_progress,real ? 255 : 369,LV_ANIM_OFF);
                }
            }
            if (snap_cue_single) {
                unsigned seq=app.audio.track_seq,queue=app.audio.queue_version,pos=app.audio.elapsed_ms;
                unsigned aa=app.audio.ab_start_plus_one,bb=app.audio.ab_end_ms;
                open_play_tools(&app);
                lv_obj_send_event(app.popup_btns[5],LV_EVENT_CLICKED,NULL);
                navigation_ok= navigation_ok && !app.cue_full_view && app.cue_virtual &&
                    app.audio.track_seq==seq && app.audio.queue_version==queue &&
                    app.audio.elapsed_ms==pos && app.audio.ab_start_plus_one==aa && app.audio.ab_end_ms==bb;
            } else {
                open_play_tools(&app);
                lv_obj_send_event(app.popup_btns[snap_ab ? 0 : 4],LV_EVENT_CLICKED,NULL);
                navigation_ok = navigation_ok && app.popup_kind==(snap_ab ? MENU_AB_EDIT : MENU_CUE_MARKS);
                if (snap_ab) {
                    lv_obj_send_event(app.popup_btns[0],LV_EVENT_CLICKED,NULL);
                    navigation_ok = navigation_ok && app.seek_editing && app.timeline.cursor_visible;
                }
            }
            app.audio.active=false;
        } else if (snap_tools) {
            if (!app.library.root)
                app.library.root = strdup("/sd/music");
            open_play_tools(&app);
            navigation_ok = navigation_ok && app.popup_kind == MENU_PLAY_TOOLS &&
                !strcmp(lv_label_get_text(app.popup_labels[2]), "定位当前歌曲");
            back(&app);
            navigation_ok = navigation_ok && app.popup_kind == MENU_MORE &&
                !strcmp(lv_label_get_text(app.popup_labels[7]), "播放工具");
            navigation_ok = navigation_ok && lv_group_get_focused(app.nav.group) == app.popup_btns[7];
            snprintf(app.audio.active_path, sizeof app.audio.active_path, "%s", names[0]);
            app.audio.active = true;
            lv_obj_send_event(app.popup_btns[7], LV_EVENT_CLICKED, NULL);
            lv_obj_send_event(app.popup_btns[2], LV_EVENT_CLICKED, NULL);
            navigation_ok = navigation_ok && app.page == PAGE_LIST && app.list_mode == LIST_BROWSER &&
                app.browser.count == 1 && !strcmp(app.browser.entries[0].name, "Brave Shine.flac") &&
                app.quick_return_player;
            if (!navigation_ok)
                fprintf(stderr,"tools: directory navigation failed, page %d mode %d rows %zu popup %d\n",
                        app.page, app.list_mode, app.browser.count, app.popup_kind);
            back(&app);
            app.audio.active = false;
            navigation_ok = navigation_ok && app.page == PAGE_PLAYER && !app.quick_return_player;
            atomic_store(&app.audio.ab_start_plus_one, 42501);
            open_play_tools(&app);
        } else if (snap_more) {
            app.more_quick = false;
            update_more_overlay(&app);
            app.popup_kind = MENU_MORE;
            app.popup_count = MORE_ITEMS;
            lv_obj_set_flag(app.popup_thumb_box, LV_OBJ_FLAG_HIDDEN, true);
            lv_obj_set_flag(app.popup_info_sub, LV_OBJ_FLAG_HIDDEN, true);
            lv_obj_set_flag(app.popup_info_meta, LV_OBJ_FLAG_HIDDEN, true);
            for (size_t i = 0; i < POPUP_MAX_ITEMS; ++i)
                lv_obj_set_flag(app.popup_btns[i], LV_OBJ_FLAG_HIDDEN, i >= MORE_ITEMS);
            lv_obj_remove_flag(app.popup_overlay, LV_OBJ_FLAG_HIDDEN);
            lv_obj_update_layout(app.popup_overlay);
            lv_obj_center(app.popup_overlay);
            lv_obj_move_foreground(app.popup_overlay);
            epass_nav_begin_page(&app.nav);
            for (int i = 0; i < 5; ++i)
                epass_nav_add(&app.nav, app.popup_btns[i]);
        }
    }
    if (snap_rescan_root) {
        char tmp[] = "/tmp/sonix-rescan-XXXXXX";
        if (!mkdtemp(tmp)) {
            navigation_ok = false;
        } else {
            free(app.library.root);
            app.library.root = strdup(tmp);
            bool started = app.library.root &&
                           music_library_rescan_async(&app.library, app.library.root, false);
            if (started) {
                pthread_join(app.library.worker, NULL);
                app.library.worker_active = false;
            }
            navigation_ok = navigation_ok && started && app.library.root &&
                            !strcmp(app.library.root, tmp) &&
                            !strstr(app.library.scan_msg, "无法读取音乐目录");
            rmdir(tmp);
        }
    }
    if (!strcmp(page_name, "transient")) {
        open_settings(&app);
        move_list_to_index(&app, 11);
        transient_open(&app);
        navigation_ok = navigation_ok && transient_visible();
        transient_key(&app, HAL_KEY_2);
        transient_key(&app, HAL_KEY_4);
        navigation_ok = navigation_ok && !transient_visible() && app.list_mode == LIST_SETTINGS;
        transient_open(&app);
    }
    bool guide_menu = !strcmp(page_name, "guide-menu");
    bool guide_flow = !strcmp(page_name, "guide-flow");
    if (guide_menu || guide_flow) {
        open_settings(&app);
        move_list_to_index(&app, SETTINGS_ITEMS - 1);
        app.user_enter_dispatch = true;
        lv_obj_send_event(app.list_rows[app.list_focus_row], LV_EVENT_CLICKED, NULL);
        app.user_enter_dispatch = false;
        navigation_ok = navigation_ok && app.list_mode == LIST_GUIDE &&
                        list_total_count(&app) == guide_topic_count();
        if (guide_flow && navigation_ok) {
            for (size_t i = 0; i < guide_topic_count(); ++i) {
                move_list_to_index(&app, i);
                app.user_enter_dispatch = true;
                lv_obj_send_event(app.list_rows[app.list_focus_row], LV_EVENT_CLICKED, NULL);
                app.user_enter_dispatch = false;
                navigation_ok = navigation_ok && app.page == PAGE_DETAILS &&
                                !strcmp(lv_label_get_text(app.details_hdr_label), guide_topic_title(i)) &&
                                strstr(lv_label_get_text(app.details_text), "例：");
                back(&app);
                navigation_ok = navigation_ok && app.page == PAGE_LIST &&
                                app.list_mode == LIST_GUIDE && app.list_focus_row == i;
            }
            back(&app);
            navigation_ok = navigation_ok && app.list_mode == LIST_SETTINGS &&
                            app.list_offset + app.list_focus_row == SETTINGS_ITEMS - 1;
            open_guide(&app);
            move_list_to_index(&app, 4);
            open_guide_topic(&app, 4);
        }
    }
    bool cue_details = !strcmp(page_name,"cue-details");
    bool cue_whole_details = !strcmp(page_name,"cue-whole-details");
    if (!strcmp(page_name,"cue-library") || cue_details || cue_whole_details) {
        const char *fixture=getenv("SONIX_CUE_REAL");
        if (!fixture || !*fixture) return 1;
        char root[1024];
        snprintf(root,sizeof root,"%s",fixture);
        char *slash=strrchr(root,'/');
        if (!slash) return 1;
        *slash=0;
        music_index_list_close(&app.items);
        music_library_close(&app.library);
        if (!music_library_open(&app.library,root,NULL) || !open_browser(&app,strdup(fixture)))
            return 1;
        navigation_ok = navigation_ok && app.browser.count==7 && app.browser.entries[0].whole_cue;
        navigation_ok = navigation_ok &&
                        !strcmp(lv_label_get_text(app.list_names[0]), "全轨播放");
        if (cue_details || cue_whole_details) {
            char track_path[1024];
            size_t i = cue_details ? 1 : 0;
            if (!music_library_copy_track(&app.library, app.browser.entries[i].track_index,
                                          track_path, sizeof track_path, NULL))
                return 1;
            open_details_for_path(&app, track_path);
            const char *details = lv_label_get_text(app.details_text);
            navigation_ok = navigation_ok && app.page == PAGE_DETAILS &&
                strstr(details, cue_details ? "CUE 逻辑分轨" : "CUE 全轨播放") &&
                strstr(details, "CUE 文件") &&
                (!cue_details || (strstr(details, "原文件区间") && strstr(details, "原音频文件")));
        }
    }
    if (!strcmp(page_name, "background-menu")) {
        show_page(&app, PAGE_HOME);
        app.session_available = true;
        atomic_store(&app.audio.running, true);
        back(&app);
        navigation_ok = navigation_ok && app.exit_open && app.exit_count == 3;
        lv_obj_send_event(app.exit_btns[0], LV_EVENT_CLICKED, NULL);
        navigation_ok = navigation_ok && !app.exit_open && !app.exit_requested;
        back(&app);
        lv_obj_send_event(app.exit_btns[2], LV_EVENT_CLICKED, NULL);
        navigation_ok = navigation_ok && app.background_requested && app.exit_requested;
        app.background_requested = app.exit_requested = false;
        app.exit_open = false;
        back(&app);
        atomic_store(&app.audio.running, false);
    }
    lv_refr_now(display);
    FILE *output = fopen(path, "wb");
    int result = !navigation_ok || !output || fwrite(frame, 1, 360u * 640u * 2u, output) !=
                            360u * 640u * 2u;
    if (output)
        fclose(output);
    if (snap_indicator_fade) {
        lv_tick_inc(250);
        epass_key_indicator_tick(&app.key_indicator);
        result |= app.key_indicator.visible ||
                  !lv_obj_has_flag(app.key_indicator.root, LV_OBJ_FLAG_HIDDEN);
    }
    if (!strcmp(page_name, "background-menu")) {
        unsigned volume = atomic_load(&app.audio.volume);
        atomic_store(&app.audio.track_seq, 42);
        sonix_foreground_ui_release(&app, false);
        memset(&app.platform, 0, sizeof(app) - offsetof(sonix_app_t, platform));
        lv_init();
        app.platform.width = 360;
        app.platform.height = 640;
        display = lv_display_create(360, 640);
        if (!display) return 1;
        app.platform.display = display;
        lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
        lv_display_set_flush_cb(display, snapshot_flush);
        lv_display_set_buffers(display, frame, NULL, 360u * 640u * 2u,
                               LV_DISPLAY_RENDER_MODE_DIRECT);
        if (!sonix_foreground_ui_build(&app)) return 1;
        show_page(&app, PAGE_PLAYER);
        lv_refr_now(display);
        result |= atomic_load(&app.audio.volume) != volume ||
                  atomic_load(&app.audio.track_seq) != 42;
        sonix_foreground_ui_release(&app, false);
        music_audio_destroy(&app.audio);
        sonix_state_free(&app.state_cfg);
        free(frame);
        return result;
    }
    music_index_list_close(&app.items);
    music_groups_close(&app.groups);
    sonix_state_free(&app.state_cfg);
    free(app.queue_slots);
    sonix_cover_free(&app.cover);
    sonix_cover_free(&app.ctx_cover);
    music_audio_destroy(&app.audio);
    free(app.cue);
    epass_volume_overlay_deinit(&app.volume);
    epass_key_indicator_deinit(&app.key_indicator);
    epass_nav_deinit(&app.nav);
    lv_display_delete(display);
    free_lyric_render_buffers(&app);
    sonix_vis_free(&app.vis);
    if (app.font_mini)
        lv_freetype_font_delete(app.font_mini);
    if (app.font_small)
        lv_freetype_font_delete(app.font_small);
    if (app.font_body)
        lv_freetype_font_delete(app.font_body);
    if (app.font_large)
        lv_freetype_font_delete(app.font_large);
    music_library_close(&app.library);
    free(frame);
    return result;
}
