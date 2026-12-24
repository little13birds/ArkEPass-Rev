#include "platform.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

static uint32_t tick_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)((uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u);
}

static void flush_cb(lv_display_t *display, const lv_area_t *area, uint8_t *pixels)
{
    (void)area;
    ebook_platform_t *platform = lv_display_get_user_data(display);
    if (lv_display_flush_is_last(display)) {
        int idx = pixels == platform->buffers[1].vaddr ? 1 : 0;
        hal_display_mount_layer(&platform->drm, 2, 0, 0, &platform->buffers[idx]);
    }
    lv_display_flush_ready(display);
}

bool ebook_platform_init(ebook_platform_t *platform)
{
    memset(platform, 0, sizeof(*platform));
    if (hal_display_init(&platform->drm) < 0)
        return false;
    hal_display_display_size(&platform->drm, &platform->width, &platform->height);
    if (platform->width <= 0 || platform->height <= 0 ||
        hal_display_init_layer(&platform->drm, 2, platform->width, platform->height,
                               HAL_DISPLAY_LAYER_MODE_RGB565) < 0 ||
        hal_display_allocate_buffer(&platform->drm, 2, &platform->buffers[0]) < 0 ||
        hal_display_allocate_buffer(&platform->drm, 2, &platform->buffers[1]) < 0 ||
        hal_display_mount_layer(&platform->drm, 2, 0, 0, &platform->buffers[0]) < 0)
        goto fail;
    /* LVGL DIRECT rendering into both buffers requires tightly packed rows. */
    if (platform->buffers[0].pitch != (uint32_t)platform->width * 2u)
        goto fail;
    lv_init();
    lv_tick_set_cb(tick_ms);
    platform->display = lv_display_create(platform->width, platform->height);
    if (!platform->display)
        goto fail;
    lv_display_set_color_format(platform->display, LV_COLOR_FORMAT_RGB565);
    size_t bytes = (size_t)platform->width * (size_t)platform->height * 2u;
    lv_display_set_user_data(platform->display, platform);
    lv_display_set_flush_cb(platform->display, flush_cb);
    lv_display_set_buffers(platform->display, platform->buffers[0].vaddr,
                           platform->buffers[1].vaddr, bytes,
                           LV_DISPLAY_RENDER_MODE_DIRECT);
    if (hal_input_init(&platform->input) <= 0)
        goto fail;
    return true;
fail:
    ebook_platform_destroy(platform);
    return false;
}

bool ebook_platform_read_event(ebook_platform_t *platform, hal_input_event_t *event)
{
    return platform && event && hal_input_next_event(&platform->input, event);
}

void ebook_platform_set_brightness(int level)
{
    if (level < 1)
        level = 1;
    if (level > 9)
        level = 9;
    FILE *fp = fopen("/sys/class/backlight/backlight/brightness", "w");
    if (fp) {
        fprintf(fp, "%d\n", level);
        fclose(fp);
    }
}

void ebook_platform_destroy(ebook_platform_t *platform)
{
    if (!platform)
        return;
    hal_input_destroy(&platform->input);
    if (platform->display)
        lv_display_delete(platform->display);
    hal_display_free_buffer(&platform->drm, 2, &platform->buffers[0]);
    hal_display_free_buffer(&platform->drm, 2, &platform->buffers[1]);
    hal_display_destroy(&platform->drm);
    memset(platform, 0, sizeof(*platform));
}
