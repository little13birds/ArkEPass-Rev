#pragma once

#include <lvgl.h>
#include <stdbool.h>

#include "hal_input.h"
#include "epass_adjust.h"

typedef struct {
    lv_obj_t *veil, *pill;
    lv_obj_t *label;
    lv_obj_t *bar;
    unsigned (*get)(void *user);
    void (*set)(void *user, unsigned percent);
    void *user;
    bool visible;
    epass_adjust_t adjust;
} epass_volume_overlay_t;

/* Call on the LVGL thread. The callbacks connect to the application's gain control. */
void epass_volume_overlay_init(epass_volume_overlay_t *overlay,
                               unsigned (*get)(void *),
                               void (*set)(void *, unsigned), void *user);
void epass_volume_overlay_show(epass_volume_overlay_t *overlay);
void epass_volume_overlay_hide(epass_volume_overlay_t *overlay);
bool epass_volume_overlay_handle_event(epass_volume_overlay_t *overlay,
                                       const hal_input_event_t *event);
void epass_volume_overlay_tick(epass_volume_overlay_t *overlay);
void epass_volume_overlay_deinit(epass_volume_overlay_t *overlay);

static inline void epass_volume_overlay_place(epass_volume_overlay_t *overlay, int top)
{
    if (overlay->pill)
        lv_obj_align(overlay->pill, LV_ALIGN_TOP_MID, 0, top);
}
