#pragma once

#include <lvgl.h>
#include <stdbool.h>
#include "hal_input.h"

/* One focus group for the visible page, regardless of its layout. UI thread only. */
typedef struct {
    lv_group_t *group;
    lv_style_t focus_style;
    bool style_ready;
    bool has_items;
    void (*back)(void *user);
    void *back_user;
    void (*long_enter)(void *user);
    void *long_enter_user;
    void (*long_back)(void *user);
    void *long_back_user;
    uint32_t enter_down_tick;
    uint32_t long_enter_ms;
    uint32_t back_down_tick;
    uint32_t long_back_ms;
    bool enter_down;
    bool enter_long_fired;
    bool back_down;
    bool back_long_fired;
} epass_nav_t;

typedef enum {
    EPASS_NAV_PREV,
    EPASS_NAV_NEXT,
    EPASS_NAV_ENTER,
    EPASS_NAV_BACK,
} epass_nav_key_t;

void epass_nav_init(epass_nav_t *nav, void (*back)(void *), void *user);
/* Re-register visible buttons after each screen change or list rebuild. */
void epass_nav_begin_page(epass_nav_t *nav);
void epass_nav_add(epass_nav_t *nav, lv_obj_t *button);
void epass_nav_key(epass_nav_t *nav, epass_nav_key_t key);
/* When set, short Enter fires on release and long Enter fires from tick(). */
void epass_nav_set_long_enter(epass_nav_t *nav, uint32_t threshold_ms,
                              void (*callback)(void *), void *user);
/* With long Back enabled, short Back fires on release. */
void epass_nav_set_long_back(epass_nav_t *nav, uint32_t threshold_ms,
                             void (*callback)(void *), void *user);
void epass_nav_tick(epass_nav_t *nav);
bool epass_nav_handle_hal_event(epass_nav_t *nav, const hal_input_event_t *event);
/* Call after page objects have been destroyed. */
void epass_nav_deinit(epass_nav_t *nav);

