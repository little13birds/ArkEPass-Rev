#include "epass_volume_overlay.h"

#include <string.h>

static unsigned clamp_volume(unsigned percent)
{
    return percent > 100 ? 100 : percent;
}

static void refresh(epass_volume_overlay_t *overlay)
{
    unsigned percent = clamp_volume(overlay->get(overlay->user));
    lv_label_set_text_fmt(overlay->label, "%u%%", percent);
    lv_bar_set_value(overlay->bar, (int32_t)percent, LV_ANIM_OFF);
}

static void adjust_volume(epass_volume_overlay_t *overlay, int dir, unsigned step)
{
    int value = (int)clamp_volume(overlay->get(overlay->user)) + dir * (int)step;
    if (value < 0)
        value = 0;
    if (value > 100)
        value = 100;
    if ((unsigned)value != clamp_volume(overlay->get(overlay->user))) {
        overlay->set(overlay->user, (unsigned)value);
        refresh(overlay);
    }
}

void epass_volume_overlay_init(epass_volume_overlay_t *overlay,
                               unsigned (*get)(void *),
                               void (*set)(void *, unsigned), void *user)
{
    memset(overlay, 0, sizeof(*overlay));
    overlay->get = get;
    overlay->set = set;
    overlay->user = user;
    overlay->veil = lv_obj_create(lv_layer_top());
    lv_obj_set_size(overlay->veil, lv_pct(100), lv_pct(100));
    lv_obj_set_style_bg_opa(overlay->veil, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(overlay->veil, 0, 0);
    lv_obj_set_style_pad_all(overlay->veil, 0, 0);
    lv_obj_add_flag(overlay->veil, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *pill = overlay->pill = lv_obj_create(overlay->veil);
    lv_obj_set_width(pill, lv_pct(90));
    lv_obj_set_height(pill, 72);
    epass_volume_overlay_place(overlay, 96);
    lv_obj_set_style_radius(pill, 36, 0);
    lv_obj_set_style_bg_color(pill, lv_color_hex(0x202832), 0);
    lv_obj_set_style_bg_opa(pill, LV_OPA_90, 0);
    lv_obj_set_style_border_width(pill, 0, 0);
    lv_obj_set_style_pad_hor(pill, 20, 0);
    lv_obj_set_flex_flow(pill, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(pill, LV_FLEX_ALIGN_SPACE_BETWEEN,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    lv_obj_t *icon = lv_label_create(pill);
    lv_label_set_text(icon, "VOL");
    lv_obj_set_style_text_color(icon, lv_color_white(), 0);

    overlay->bar = lv_bar_create(pill);
    lv_obj_set_width(overlay->bar, lv_pct(52));
    lv_obj_set_height(overlay->bar, 8);
    lv_bar_set_range(overlay->bar, 0, 100);
    lv_obj_set_style_bg_color(overlay->bar, lv_color_hex(0x4ac9f0), LV_PART_INDICATOR);

    overlay->label = lv_label_create(pill);
    lv_obj_set_width(overlay->label, 50);
    lv_obj_set_style_text_color(overlay->label, lv_color_white(), 0);
    lv_label_set_text(overlay->label, "0%");
}

void epass_volume_overlay_show(epass_volume_overlay_t *overlay)
{
    if (!overlay->veil || !overlay->get || !overlay->set)
        return;
    refresh(overlay);
    epass_adjust_cancel(&overlay->adjust);
    overlay->visible = true;
    lv_obj_remove_flag(overlay->veil, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(overlay->veil);
}

void epass_volume_overlay_hide(epass_volume_overlay_t *overlay)
{
    if (!overlay->veil)
        return;
    overlay->visible = false;
    epass_adjust_cancel(&overlay->adjust);
    lv_obj_add_flag(overlay->veil, LV_OBJ_FLAG_HIDDEN);
}

bool epass_volume_overlay_handle_event(epass_volume_overlay_t *overlay,
                                       const hal_input_event_t *event)
{
    if (!overlay->visible || !event)
        return false;
    if (event->key == HAL_KEY_1 || event->key == HAL_KEY_2) {
        int dir = event->key == HAL_KEY_1 ? -1 : 1;
        if (event->pressed && !event->repeat)
            epass_adjust_begin(&overlay->adjust, dir, lv_tick_get());
        else if (!event->pressed) {
            bool was_repeated = overlay->adjust.repeated;
            epass_adjust_release_t result = epass_adjust_end(&overlay->adjust,
                                                               dir, lv_tick_get());
            if (result == EPASS_ADJUST_SHORT ||
                (result == EPASS_ADJUST_LONG && !was_repeated))
                adjust_volume(overlay, dir, 1);
        }
    } else if (event->pressed &&
               (event->key == HAL_KEY_3 || event->key == HAL_KEY_4) && !event->repeat) {
        epass_volume_overlay_hide(overlay);
    }
    return true;
}

void epass_volume_overlay_tick(epass_volume_overlay_t *overlay)
{
    static const epass_ramp_tier_t tiers[] = {
        { 0u, 1u }, { 1200u, 2u }, { 2400u, 4u }
    };
    if (!overlay->visible)
        return;
    uint32_t held;
    if (epass_adjust_poll_ex(&overlay->adjust, lv_tick_get(), 160u, &held))
        adjust_volume(overlay, overlay->adjust.dir, epass_ramp_step(tiers, 3u, held));
}

void epass_volume_overlay_deinit(epass_volume_overlay_t *overlay)
{
    if (overlay->veil)
        lv_obj_delete(overlay->veil);
    memset(overlay, 0, sizeof(*overlay));
}
