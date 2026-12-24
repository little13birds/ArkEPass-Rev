#pragma once

#include "hal_display.h"
#include "hal_input.h"
#include <lvgl.h>
#include <stdbool.h>

typedef struct {
    hal_display_t drm;
    hal_buffer_t buffers[2];
    lv_display_t *display;
    hal_input_t input;
    int width, height;
} ebook_platform_t;

bool ebook_platform_init(ebook_platform_t *platform);
void ebook_platform_destroy(ebook_platform_t *platform);
/* Returns false when no event is queued. Events keep pressed/released/repeat. */
bool ebook_platform_read_event(ebook_platform_t *platform, hal_input_event_t *event);
void ebook_platform_set_brightness(int level);
