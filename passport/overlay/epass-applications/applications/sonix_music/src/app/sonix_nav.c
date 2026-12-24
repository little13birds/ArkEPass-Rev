#define _POSIX_C_SOURCE 200809L
#include "sonix_app.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    size_t count;
    size_t current;
    uint32_t interval_ms;
    const epass_ramp_tier_t *tiers;
    size_t tier_count;
    bool defer_short;
    void (*apply)(sonix_app_t *app, size_t next_idx);
} cursor_view_t;

const char *group_kind_title(music_group_kind_t kind)
{
    switch (kind) {
    case MUSIC_GROUP_ALBUM: return "专辑";
    case MUSIC_GROUP_ARTIST: return "艺人";
    case MUSIC_GROUP_ALBUM_ARTIST: return "专辑艺人";
    case MUSIC_GROUP_GENRE: return "流派";
    case MUSIC_GROUP_PLAYLIST: return "本地歌单";
    case MUSIC_GROUP_YEAR: return "年份";
    default: return "分类";
    }
}

void nav_stack_clear(sonix_app_t *app)
{
    app->nav_depth = 0;
}

page_t nav_stack_top_page(const sonix_app_t *app)
{
    return app->nav_depth > 0 ? app->nav_stack[app->nav_depth - 1u].page : PAGE_HOME;
}

static void nav_snapshot_current(const sonix_app_t *app, const char *child_key,
                                 nav_entry_t *out)
{
    memset(out, 0, sizeof(*out));
    out->page = app->page;
    out->list_mode = app->list_mode;
    out->group_kind = app->group_kind;
    if (app->page == PAGE_LIST) {
        out->offset = app->list_offset;
        out->focus_idx = app->list_focus_row;
        if (app->list_mode == LIST_GROUP_TRACKS)
            snprintf(out->key, sizeof(out->key), "%s", app->group_title);
        else if (app->list_mode == LIST_BROWSER && app->browser_dir)
            snprintf(out->key, sizeof(out->key), "%s", app->browser_dir);
        else if (app->list_mode == LIST_SEARCH)
            snprintf(out->key, sizeof(out->key), "%s", app->search_query);
    } else if (app->page == PAGE_HOME) {
        out->focus_idx = app->home_focus_index;
    } else if (app->page == PAGE_SEARCH) {
        out->focus_idx = app->search_focus_idx;
    }
    if (child_key && child_key[0])
        snprintf(out->child_key, sizeof(out->child_key), "%s", child_key);
}

void nav_push_current(sonix_app_t *app, const char *child_key)
{
    if (app->nav_depth >= NAV_STACK_MAX) {
        memmove(&app->nav_stack[0], &app->nav_stack[1],
                (NAV_STACK_MAX - 1u) * sizeof(app->nav_stack[0]));
        app->nav_depth = NAV_STACK_MAX - 1u;
    }
    nav_snapshot_current(app, child_key, &app->nav_stack[app->nav_depth]);
    ++app->nav_depth;
}

void move_list_to_index(sonix_app_t *app, size_t next_pos)
{
    size_t total = list_total_count(app);
    if (total == 0)
        return;
    if (next_pos >= total)
        next_pos = total - 1u;
    size_t new_offset = (next_pos / LIST_ROWS) * LIST_ROWS;
    size_t new_row = next_pos % LIST_ROWS;
    if (new_offset != app->list_offset) {
        app->list_offset = new_offset;
        update_list(app);
        populate_page_nav(app, PAGE_LIST);
    }
    if (!lv_obj_has_flag(app->list_rows[new_row], LV_OBJ_FLAG_HIDDEN)) {
        lv_group_focus_obj(app->list_rows[new_row]);
        set_list_focus(app, new_row);
    }
}

bool nav_pop_restore(sonix_app_t *app)
{
    if (app->nav_depth == 0)
        return false;
    nav_entry_t e = app->nav_stack[--app->nav_depth];
    if (e.page == PAGE_HOME) {
        if (e.focus_idx < HOME_TILES)
            app->home_focus_index = (unsigned)e.focus_idx;
        show_page(app, PAGE_HOME);
        return true;
    }
    if (e.page == PAGE_SEARCH) {
        app->search_focus_idx = e.focus_idx < SEARCH_BTNS ? e.focus_idx : 0u;
        update_search_header(app);
        show_page(app, PAGE_SEARCH);
        return true;
    }
    if (e.page == PAGE_PLAYER) {
        show_page(app, PAGE_PLAYER);
        return true;
    }
    if (e.page != PAGE_LIST)
        return false;

    size_t target_pos = e.offset + e.focus_idx;
    if (e.list_mode == LIST_BROWSER) {
        const char *fallback = app->library.root ? app->library.root : "/sd/music";
        char *dir = strdup(e.key[0] ? e.key : fallback);
        if (dir && open_browser_at(app, dir, e.child_key, e.offset, e.focus_idx))
            return true;
        show_page(app, PAGE_HOME);
        return true;
    }
    if (e.list_mode == LIST_GROUPS) {
        app->group_kind = e.group_kind;
        snprintf(app->group_title, sizeof(app->group_title), "%s",
                 group_kind_title(e.group_kind));
    } else if (e.list_mode == LIST_GROUP_TRACKS) {
        app->group_kind = e.group_kind;
        snprintf(app->group_title, sizeof(app->group_title), "%.127s", e.key);
    } else if (e.list_mode == LIST_SEARCH && strcmp(e.key, app->search_query) != 0) {
        snprintf(app->search_query, sizeof(app->search_query), "%.47s", e.key);
    }
    app->list_mode = e.list_mode;
    app->list_offset = e.offset;
    rebuild_current_list(app);
    if (e.list_mode == LIST_GROUPS && e.child_key[0]) {
        for (size_t i = 0; i < app->groups.count; ++i) {
            if (app->groups.entries[i].name &&
                strcmp(app->groups.entries[i].name, e.child_key) == 0) {
                target_pos = i;
                break;
            }
        }
    }
    present_list_at(app, e.list_mode, target_pos);
    return true;
}

static lv_obj_t *search_btn_by_idx(sonix_app_t *app, size_t idx)
{
    if (idx < 36u)
        return app->search_keys[idx];
    if (idx == 38u)
        return app->search_close_btn;
    if (idx == 36u)
        return app->search_bksp_btn;
    if (idx == 37u)
        return app->search_clear_btn;
    if (idx == 39u)
        return app->search_scope_btn;
    return NULL;
}

static size_t group_focused_idx_objs(lv_group_t *group, lv_obj_t *const *objs, size_t count)
{
    lv_obj_t *focused = group ? lv_group_get_focused(group) : NULL;
    for (size_t i = 0; i < count; ++i)
        if (focused == objs[i])
            return i;
    return 0;
}

static size_t search_focused_idx(sonix_app_t *app)
{
    lv_obj_t *focused = app->nav.group ? lv_group_get_focused(app->nav.group) : NULL;
    for (size_t i = 0; i < SEARCH_BTNS; ++i)
        if (focused == search_btn_by_idx(app, i))
            return i;
    return app->search_focus_idx < SEARCH_BTNS ? app->search_focus_idx : 0u;
}

static void focus_obj_at(sonix_app_t *app, lv_obj_t *obj)
{
    (void)app;
    if (obj && !lv_obj_has_flag(obj, LV_OBJ_FLAG_HIDDEN)) {
        lv_group_focus_obj(obj);
        lv_obj_scroll_to_view(obj, LV_ANIM_OFF);
    }
}

static void apply_popup_idx(sonix_app_t *app, size_t idx)
{
    focus_obj_at(app, app->popup_btns[idx]);
}

static void apply_exit_idx(sonix_app_t *app, size_t idx)
{
    focus_obj_at(app, app->exit_btns[idx]);
}

static void apply_home_idx(sonix_app_t *app, size_t idx)
{
    app->home_focus_index = (unsigned)idx;
    focus_obj_at(app, app->home_tiles[idx]);
}

static void apply_search_idx(sonix_app_t *app, size_t idx)
{
    app->search_focus_idx = idx;
    focus_obj_at(app, search_btn_by_idx(app, idx));
}

static bool active_cursor_view(sonix_app_t *app, cursor_view_t *out)
{
    static const epass_ramp_tier_t single_tiers[] = { { 0u, 1u } };
    static const epass_ramp_tier_t list_tiers[] = {
        { 0u, 1u }, { 1000u, 2u }, { 2000u, 4u }, { 3200u, 8u }
    };
    static const epass_ramp_tier_t search_tiers[] = {
        { 0u, 10u }
    };

    if (app->scan_modal_open) {
        *out = (cursor_view_t){
            .count = 1u, .current = 0u, .interval_ms = 200u,
            .tiers = single_tiers, .tier_count = 1u,
        };
        return true;
    }
    if (app->exit_open) {
        *out = (cursor_view_t){
            .count = app->exit_count,
            .current = group_focused_idx_objs(app->nav.group, app->exit_btns, app->exit_count),
            .interval_ms = 180u,
            .tiers = single_tiers,
            .tier_count = 1u,
            .apply = apply_exit_idx,
        };
        return true;
    }
    if (app->popup_kind != MENU_NONE) {
        size_t n = app->popup_count <= POPUP_MAX_ITEMS ? app->popup_count : POPUP_MAX_ITEMS;
        *out = (cursor_view_t){
            .count = n,
            .current = group_focused_idx_objs(app->nav.group, app->popup_btns, n),
            .interval_ms = 170u,
            .tiers = single_tiers,
            .tier_count = 1u,
            .apply = apply_popup_idx,
        };
        return true;
    }
    if (app->page == PAGE_LIST) {
        size_t total = list_total_count(app);
        size_t cur = app->list_offset + app->list_focus_row;
        if (total > 0 && cur >= total)
            cur = total - 1u;
        *out = (cursor_view_t){
            .count = total,
            .current = cur,
            .interval_ms = 140u,
            .tiers = list_tiers,
            .tier_count = 4u,
            .apply = move_list_to_index,
        };
        return true;
    }
    if (app->page == PAGE_SEARCH) {
        *out = (cursor_view_t){
            .count = SEARCH_BTNS,
            .current = search_focused_idx(app),
            .interval_ms = 500u,
            .tiers = search_tiers,
            .tier_count = 1u,
            .defer_short = true,
            .apply = apply_search_idx,
        };
        return true;
    }
    if (app->page == PAGE_HOME) {
        *out = (cursor_view_t){
            .count = HOME_TILES,
            .current = group_focused_idx_objs(app->nav.group, app->home_tiles, HOME_TILES),
            .interval_ms = 170u,
            .tiers = single_tiers,
            .tier_count = 1u,
            .apply = apply_home_idx,
        };
        return true;
    }
    return false;
}

static void cursor_step(sonix_app_t *app, const cursor_view_t *view,
                        int dir, size_t step, bool allow_wrap)
{
    if (view->count == 0)
        return;
    size_t cur = view->current < view->count ? view->current : (view->count - 1u);
    size_t next = cur;
    if (dir > 0) {
        if (cur + step < view->count)
            next = cur + step;
        else if (allow_wrap && cur + 1u == view->count)
            next = 0u;
        else
            next = view->count - 1u;
    } else if (dir < 0) {
        if (cur >= step)
            next = cur - step;
        else if (allow_wrap && cur == 0u)
            next = view->count - 1u;
        else
            next = 0u;
    }
    if (next != cur)
        view->apply(app, next);
}

void cursor_cancel(sonix_app_t *app)
{
    epass_adjust_cancel(&app->cursor_ctrl.adjust);
    app->cursor_ctrl.press_at_edge = false;
}

bool cursor_handle_key(sonix_app_t *app, const hal_input_event_t *event, uint32_t now)
{
    if (event->key != HAL_KEY_1 && event->key != HAL_KEY_2)
        return false;
    cursor_view_t view;
    if (!active_cursor_view(app, &view))
        return false;
    int dir = event->key == HAL_KEY_1 ? -1 : 1;
    if (event->pressed && !event->repeat) {
        app->cursor_ctrl.press_at_edge =
            (view.count == 0) || (dir < 0 ? view.current == 0 : view.current + 1u >= view.count);
        epass_adjust_begin(&app->cursor_ctrl.adjust, dir, now);
        if (!view.defer_short && !app->cursor_ctrl.press_at_edge)
            cursor_step(app, &view, dir, 1u, false);
    } else if (!event->pressed) {
        bool was_repeated = app->cursor_ctrl.adjust.repeated;
        epass_adjust_release_t r = epass_adjust_end(&app->cursor_ctrl.adjust, dir, now);
        if ((r == EPASS_ADJUST_SHORT && (view.defer_short || app->cursor_ctrl.press_at_edge)) ||
            (r == EPASS_ADJUST_LONG && view.defer_short && !was_repeated))
            cursor_step(app, &view, dir, 1u, true);
    }
    return true;
}

void cursor_poll(sonix_app_t *app, uint32_t now)
{
    cursor_view_t view;
    if (!active_cursor_view(app, &view))
        return;
    uint32_t held = 0;
    if (epass_adjust_poll_ex(&app->cursor_ctrl.adjust, now, view.interval_ms, &held)) {
        size_t step = epass_ramp_step(view.tiers, view.tier_count, held);
        cursor_step(app, &view, app->cursor_ctrl.adjust.dir, step, false);
    }
}
