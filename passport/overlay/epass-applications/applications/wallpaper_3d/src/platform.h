#pragma once

#include "hal_display.h"
#include "hal_input.h"
#include <lvgl.h>
#include <stdbool.h>
#include <stdint.h>

typedef enum {
    WP_UI_NONE = 0,
    WP_UI_MENU,
    WP_UI_HUD,
} wp_ui_surface_t;

typedef struct {
    hal_display_t drm;
    hal_input_t input;
    int width;
    int height;
    int hud_height;
    int hud_y;

    hal_buffer_t menu_bufs[2];
    hal_buffer_t hud_bufs[2];
    lv_display_t *menu_disp;
    lv_display_t *hud_disp;
    wp_ui_surface_t active_surface;
} wp_platform_t;

bool wp_platform_init(wp_platform_t *p);
void wp_platform_destroy(wp_platform_t *p);
void wp_platform_set_surface(wp_platform_t *p, wp_ui_surface_t surface);
bool wp_platform_read_key(wp_platform_t *p, hal_input_event_t *ev);
uint64_t wp_monotonic_ms(void);
uint64_t wp_monotonic_us(void);
