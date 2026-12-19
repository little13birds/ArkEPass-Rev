#pragma once

#include "hal_display.h"
#include "hal_input.h"
#include <lvgl.h>
#include <stdbool.h>

typedef enum {
    VP_KEY_NONE = 0,
    VP_KEY_PREV,
    VP_KEY_NEXT,
    VP_KEY_ENTER,
    VP_KEY_BACK
} vp_key_t;

/* UI 要测长按/连按，所以上报按下与抬起(repeat 也算按下) */
typedef struct {
    vp_key_t key;
    bool pressed;
    bool repeat;
} vp_key_event_t;

typedef struct {
    hal_display_t drm;
    /* The UI uses the top rows of the buffer for cropped playback overlays. */
    hal_buffer_t bar_buffers[2];
    lv_display_t *display;
    int last_flushed;
    int ui_height;
    hal_buffer_t probe_buffers[2];
    bool probe_enabled;
    int probe_phase;
    unsigned probe_buffer;
    uint32_t probe_start_ms, probe_next_flip_ms;
    hal_input_t input;
    int width, height;          /* 整屏 */
    int bar_width, bar_height;
} vp_platform_t;

bool vp_platform_init(vp_platform_t *platform);
void vp_platform_destroy(vp_platform_t *platform);

/* 取一条按键事件；无事件返回 false。一次主循环内应循环取空。 */
bool vp_platform_read_key_event(vp_platform_t *platform, vp_key_event_t *ev);

void vp_platform_show_ui(vp_platform_t *platform, int height);

uint32_t vp_platform_probe_tick(vp_platform_t *platform);
