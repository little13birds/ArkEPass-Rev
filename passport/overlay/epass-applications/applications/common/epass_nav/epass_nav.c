#include "epass_nav.h"

#include <string.h>

void epass_nav_init(epass_nav_t *nav, void (*back)(void *), void *user)
{
    memset(nav, 0, sizeof(*nav));
    nav->back = back;
    nav->back_user = user;
    lv_style_init(&nav->focus_style);
    lv_style_set_outline_width(&nav->focus_style, 3);
    lv_style_set_outline_color(&nav->focus_style, lv_color_hex(0x4ac9f0));
    lv_style_set_outline_pad(&nav->focus_style, 2);
    nav->style_ready = true;
    epass_nav_begin_page(nav);
}

void epass_nav_begin_page(epass_nav_t *nav)
{
    if (nav->group)
        lv_group_delete(nav->group);
    nav->group = lv_group_create();
    nav->has_items = false;
    if (nav->group)
        lv_group_set_wrap(nav->group, true);
}

void epass_nav_add(epass_nav_t *nav, lv_obj_t *button)
{
    if (!nav->group || !button)
        return;
    lv_obj_remove_style(button, &nav->focus_style, LV_STATE_FOCUSED);
    lv_obj_add_style(button, &nav->focus_style, LV_STATE_FOCUSED);
    lv_group_add_obj(nav->group, button);
    if (!nav->has_items) {
        lv_group_focus_obj(button);
        nav->has_items = true;
    }
}

void epass_nav_key(epass_nav_t *nav, epass_nav_key_t key)
{
    if (key == EPASS_NAV_BACK) {
        if (nav->back)
            nav->back(nav->back_user);
        return;
    }
    if (!nav->group || !nav->has_items)
        return;
    if (key == EPASS_NAV_PREV)
        lv_group_focus_prev(nav->group);
    else if (key == EPASS_NAV_NEXT)
        lv_group_focus_next(nav->group);
    lv_obj_t *focused = lv_group_get_focused(nav->group);
    if (!focused)
        return;
    if (key == EPASS_NAV_ENTER)
        lv_obj_send_event(focused, LV_EVENT_CLICKED, NULL);
    else
        lv_obj_scroll_to_view(focused, LV_ANIM_OFF);
}

void epass_nav_set_long_enter(epass_nav_t *nav, uint32_t threshold_ms,
                              void (*callback)(void *), void *user)
{
    nav->long_enter = callback;
    nav->long_enter_user = user;
    nav->long_enter_ms = threshold_ms;
    nav->enter_down = false;
    nav->enter_long_fired = false;
}

void epass_nav_set_long_back(epass_nav_t *nav, uint32_t threshold_ms,
                             void (*callback)(void *), void *user)
{
    nav->long_back = callback;
    nav->long_back_user = user;
    nav->long_back_ms = threshold_ms;
    nav->back_down = false;
    nav->back_long_fired = false;
}

void epass_nav_tick(epass_nav_t *nav)
{
    if (nav->long_enter && nav->enter_down && !nav->enter_long_fired &&
        lv_tick_elaps(nav->enter_down_tick) >= nav->long_enter_ms) {
        nav->enter_long_fired = true;
        nav->enter_down = false;
        nav->long_enter(nav->long_enter_user);
    }
    if (nav->long_back && nav->back_down && !nav->back_long_fired &&
        lv_tick_elaps(nav->back_down_tick) >= nav->long_back_ms) {
        nav->back_long_fired = true;
        nav->back_down = false;
        nav->long_back(nav->long_back_user);
    }
}

bool epass_nav_handle_hal_event(epass_nav_t *nav, const hal_input_event_t *event)
{
    if (!event)
        return false;
    if (event->key == HAL_KEY_3 && nav->long_enter) {
        if (event->pressed) {
            if (!event->repeat && !nav->enter_down) {
                nav->enter_down = true;
                nav->enter_down_tick = lv_tick_get();
                nav->enter_long_fired = false;
            }
        } else if (nav->enter_down) {
            epass_nav_tick(nav);
            nav->enter_down = false;
            if (!nav->enter_long_fired)
                epass_nav_key(nav, EPASS_NAV_ENTER);
        }
        return true;
    }
    if (event->key == HAL_KEY_4 && nav->long_back) {
        if (event->pressed) {
            if (!event->repeat && !nav->back_down) {
                nav->back_down = true;
                nav->back_down_tick = lv_tick_get();
                nav->back_long_fired = false;
            }
        } else if (nav->back_down) {
            epass_nav_tick(nav);
            nav->back_down = false;
            if (!nav->back_long_fired)
                epass_nav_key(nav, EPASS_NAV_BACK);
        }
        return true;
    }
    if (!event->pressed)
        return false;
    switch (event->key) {
    case HAL_KEY_1:
        epass_nav_key(nav, EPASS_NAV_PREV);
        return true;
    case HAL_KEY_2:
        epass_nav_key(nav, EPASS_NAV_NEXT);
        return true;
    case HAL_KEY_3:
        if (!event->repeat)
            epass_nav_key(nav, EPASS_NAV_ENTER);
        return true;
    case HAL_KEY_4:
        if (!event->repeat)
            epass_nav_key(nav, EPASS_NAV_BACK);
        return true;
    default:
        return false;
    }
}

void epass_nav_deinit(epass_nav_t *nav)
{
    if (nav->group)
        lv_group_delete(nav->group);
    if (nav->style_ready)
        lv_style_reset(&nav->focus_style);
    memset(nav, 0, sizeof(*nav));
}

