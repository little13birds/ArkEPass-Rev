#pragma once

#include <lvgl.h>
#include <stdbool.h>
#include <stdint.h>
#include "hal_input.h"

/* Passive on-screen key feedback. It never joins an LVGL focus group. */
typedef struct {
    lv_obj_t *root, *ring, *key_label, *action_label, *hint_label;
    hal_key_t key;
    uint32_t pressed_at, released_at, hold_ms, stage2_ms;
    bool down, visible, long_shown, stage2_shown;
    char short_action[48], long_action[48], stage2_action[48];
} epass_key_indicator_t;

void epass_key_indicator_init(epass_key_indicator_t *indicator,
                              const lv_font_t *body_font, const lv_font_t *small_font);
void epass_key_indicator_event(epass_key_indicator_t *indicator,
                               const hal_input_event_t *event,
                               const char *short_action, const char *long_action,
                               uint32_t hold_ms);
void epass_key_indicator_set_stage2(epass_key_indicator_t *indicator,
                                    const char *stage2_action,
                                    uint32_t stage2_total_ms);
void epass_key_indicator_tick(epass_key_indicator_t *indicator);
void epass_key_indicator_deinit(epass_key_indicator_t *indicator);

/* Drop feedback owned by a page that is no longer visible. */
static inline void epass_key_indicator_clear(epass_key_indicator_t *indicator)
{
    indicator->down = indicator->visible = false;
    if (indicator->root)
        lv_obj_add_flag(indicator->root, LV_OBJ_FLAG_HIDDEN);
}
