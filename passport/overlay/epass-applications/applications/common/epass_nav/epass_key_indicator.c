#include "epass_key_indicator.h"

#include <stdio.h>
#include <string.h>

enum { HIDE_MS = 400, PANEL_W = 222, PANEL_H = 58 };

static void set_text(epass_key_indicator_t *indicator, bool long_action)
{
    lv_label_set_text(indicator->action_label,
                      long_action ? indicator->long_action : indicator->short_action);
    if (long_action)
        lv_label_set_text(indicator->hint_label, "已触发");
    else if (indicator->long_action[0])
        lv_label_set_text_fmt(indicator->hint_label, "长按: %s", indicator->long_action);
    else
        lv_label_set_text(indicator->hint_label, "");
}

void epass_key_indicator_init(epass_key_indicator_t *indicator,
                              const lv_font_t *body_font, const lv_font_t *small_font)
{
    memset(indicator, 0, sizeof(*indicator));
    indicator->root = lv_obj_create(lv_layer_top());
    lv_obj_set_pos(indicator->root, 8, 8);
    lv_obj_set_size(indicator->root, PANEL_W, PANEL_H);
    lv_obj_set_style_radius(indicator->root, 13, 0);
    lv_obj_set_style_bg_color(indicator->root, lv_color_hex(0x1c232b), 0);
    lv_obj_set_style_bg_opa(indicator->root, LV_OPA_80, 0);
    lv_obj_set_style_border_width(indicator->root, 0, 0);
    lv_obj_set_style_pad_all(indicator->root, 0, 0);
    lv_obj_remove_flag(indicator->root, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(indicator->root, LV_OBJ_FLAG_HIDDEN);

    indicator->ring = lv_arc_create(indicator->root);
    lv_obj_set_pos(indicator->ring, 6, 6);
    lv_obj_set_size(indicator->ring, 46, 46);
    lv_arc_set_rotation(indicator->ring, 270);
    lv_arc_set_bg_angles(indicator->ring, 0, 360);
    lv_arc_set_range(indicator->ring, 0, 100);
    lv_arc_set_value(indicator->ring, 0);
    lv_obj_set_style_arc_width(indicator->ring, 4, LV_PART_MAIN);
    lv_obj_set_style_arc_width(indicator->ring, 4, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(indicator->ring, lv_color_hex(0x58636e), LV_PART_MAIN);
    lv_obj_set_style_arc_color(indicator->ring, lv_color_hex(0x62a0ea), LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(indicator->ring, LV_OPA_TRANSP, LV_PART_KNOB);
    lv_obj_set_style_border_width(indicator->ring, 0, LV_PART_KNOB);
    lv_obj_remove_flag(indicator->ring, LV_OBJ_FLAG_CLICKABLE);

    indicator->key_label = lv_label_create(indicator->root);
    lv_obj_set_pos(indicator->key_label, 16, 17);
    lv_obj_set_size(indicator->key_label, 26, 25);
    lv_obj_set_style_text_align(indicator->key_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(indicator->key_label, lv_color_white(), 0);
    if (body_font)
        lv_obj_set_style_text_font(indicator->key_label, body_font, 0);

    indicator->action_label = lv_label_create(indicator->root);
    lv_obj_set_pos(indicator->action_label, 61, 7);
    lv_obj_set_size(indicator->action_label, 151, 25);
    lv_obj_set_style_text_color(indicator->action_label, lv_color_white(), 0);
    if (body_font)
        lv_obj_set_style_text_font(indicator->action_label, body_font, 0);
    lv_label_set_long_mode(indicator->action_label, LV_LABEL_LONG_DOT);

    indicator->hint_label = lv_label_create(indicator->root);
    lv_obj_set_pos(indicator->hint_label, 61, 31);
    lv_obj_set_size(indicator->hint_label, 151, 20);
    lv_obj_set_style_text_color(indicator->hint_label, lv_color_hex(0xb5c1cc), 0);
    if (small_font)
        lv_obj_set_style_text_font(indicator->hint_label, small_font, 0);
    lv_label_set_long_mode(indicator->hint_label, LV_LABEL_LONG_DOT);
}

void epass_key_indicator_event(epass_key_indicator_t *indicator,
                               const hal_input_event_t *event,
                               const char *short_action, const char *long_action,
                               uint32_t hold_ms)
{
    if (!indicator->root || !event || event->key < HAL_KEY_1 || event->key > HAL_KEY_4)
        return;
    if (event->pressed) {
        if (event->repeat || (indicator->down && indicator->key == event->key))
            return;
        indicator->key = event->key;
        indicator->down = true;
        indicator->visible = true;
        indicator->long_shown = false;
        indicator->stage2_shown = false;
        indicator->pressed_at = lv_tick_get();
        indicator->hold_ms = long_action && *long_action ? hold_ms : 0;
        indicator->stage2_ms = 0;
        snprintf(indicator->short_action, sizeof(indicator->short_action), "%s",
                 short_action && *short_action ? short_action : "按键");
        snprintf(indicator->long_action, sizeof(indicator->long_action), "%s",
                 indicator->hold_ms ? long_action : "");
        indicator->stage2_action[0] = '\0';
        lv_label_set_text_fmt(indicator->key_label, "%u", (unsigned)event->key + 1u);
        lv_arc_set_value(indicator->ring, 0);
        lv_obj_set_style_arc_color(indicator->ring, lv_color_hex(0x62a0ea), LV_PART_INDICATOR);
        lv_obj_set_style_arc_opa(indicator->ring,
                                  indicator->hold_ms ? LV_OPA_COVER : LV_OPA_TRANSP,
                                  LV_PART_INDICATOR);
        set_text(indicator, false);
        lv_obj_set_style_opa(indicator->root, LV_OPA_COVER, 0);
        lv_obj_remove_flag(indicator->root, LV_OBJ_FLAG_HIDDEN);
        lv_obj_move_foreground(indicator->root);
    } else if (indicator->down && indicator->key == event->key) {
        epass_key_indicator_tick(indicator);
        indicator->down = false;
        indicator->released_at = lv_tick_get();
    }
}

void epass_key_indicator_set_stage2(epass_key_indicator_t *indicator,
                                    const char *stage2_action,
                                    uint32_t stage2_total_ms)
{
    if (!indicator || !indicator->down || !indicator->hold_ms ||
        !stage2_action || !*stage2_action || stage2_total_ms <= indicator->hold_ms)
        return;
    indicator->stage2_ms = stage2_total_ms;
    indicator->stage2_shown = false;
    snprintf(indicator->stage2_action, sizeof(indicator->stage2_action), "%s", stage2_action);
}

void epass_key_indicator_tick(epass_key_indicator_t *indicator)
{
    if (!indicator->root || !indicator->visible)
        return;
    if (indicator->down) {
        if (indicator->hold_ms) {
            uint32_t elapsed = lv_tick_elaps(indicator->pressed_at);
            if (indicator->stage2_ms > indicator->hold_ms && elapsed >= indicator->hold_ms) {
                if (!indicator->long_shown) {
                    indicator->long_shown = true;
                    lv_obj_set_style_arc_color(indicator->ring, lv_color_hex(0xf6b93b),
                                               LV_PART_INDICATOR);
                    lv_label_set_text(indicator->action_label, indicator->long_action);
                    lv_label_set_text_fmt(indicator->hint_label, "继续: %s",
                                          indicator->stage2_action);
                    lv_obj_move_foreground(indicator->root);
                }
                uint32_t span = indicator->stage2_ms - indicator->hold_ms;
                uint32_t s2_elapsed = elapsed - indicator->hold_ms;
                unsigned progress = s2_elapsed >= span ? 100u :
                                    (unsigned)((uint64_t)s2_elapsed * 100u / span);
                lv_arc_set_value(indicator->ring, (int32_t)progress);
                if (progress == 100u && !indicator->stage2_shown) {
                    indicator->stage2_shown = true;
                    lv_label_set_text(indicator->action_label, indicator->stage2_action);
                    lv_label_set_text(indicator->hint_label, "已触发");
                    lv_obj_move_foreground(indicator->root);
                }
            } else {
                unsigned progress = elapsed >= indicator->hold_ms ? 100u :
                                    (unsigned)((uint64_t)elapsed * 100u / indicator->hold_ms);
                lv_arc_set_value(indicator->ring, (int32_t)progress);
                if (progress == 100u && !indicator->long_shown) {
                    indicator->long_shown = true;
                    set_text(indicator, true);
                }
            }
        }
        return;
    }
    uint32_t age = lv_tick_elaps(indicator->released_at);
    if (age >= HIDE_MS) {
        indicator->visible = false;
        lv_obj_add_flag(indicator->root, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_set_style_opa(indicator->root, (lv_opa_t)(255u - age * 255u / HIDE_MS), 0);
    }
}

void epass_key_indicator_deinit(epass_key_indicator_t *indicator)
{
    if (indicator->root)
        lv_obj_delete(indicator->root);
    memset(indicator, 0, sizeof(*indicator));
}
