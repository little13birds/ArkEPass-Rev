#define _POSIX_C_SOURCE 200809L
#include "platform.h"

#include <string.h>
#include <time.h>

#define WP_HUD_HEIGHT_REF 142
#define WP_HUD_WIDTH_REF 360

static uint32_t tick_ms(void)
{
    return (uint32_t)wp_monotonic_ms();
}

uint64_t wp_monotonic_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)(ts.tv_nsec / 1000000u);
}

uint64_t wp_monotonic_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)(ts.tv_nsec / 1000u);
}

static void menu_flush_cb(lv_display_t *disp, const lv_area_t *area, uint8_t *pixels)
{
    (void)area;
    wp_platform_t *p = lv_display_get_user_data(disp);
    if (lv_display_flush_is_last(disp) && p->active_surface == WP_UI_MENU) {
        int idx = (pixels == p->menu_bufs[1].vaddr) ? 1 : 0;
        hal_display_mount_layer(&p->drm, HAL_DISPLAY_LAYER_UI, 0, 0, &p->menu_bufs[idx]);
    }
    lv_display_flush_ready(disp);
}

static void hud_flush_cb(lv_display_t *disp, const lv_area_t *area, uint8_t *pixels)
{
    (void)area;
    wp_platform_t *p = lv_display_get_user_data(disp);
    if (lv_display_flush_is_last(disp) && p->active_surface == WP_UI_HUD) {
        int idx = (pixels == p->hud_bufs[1].vaddr) ? 1 : 0;
        hal_display_mount_layer(&p->drm, HAL_DISPLAY_LAYER_UI, 0, p->hud_y, &p->hud_bufs[idx]);
    }
    lv_display_flush_ready(disp);
}

bool wp_platform_init(wp_platform_t *p)
{
    memset(p, 0, sizeof(*p));
    if (hal_display_init(&p->drm) < 0)
        return false;

    if (hal_display_display_size(&p->drm, &p->width, &p->height) < 0)
        goto fail;

    p->hud_height = WP_HUD_HEIGHT_REF * p->width / WP_HUD_WIDTH_REF;
    if (p->hud_height > p->height / 2)
        p->hud_height = p->height / 2;
    p->hud_y = p->height - p->hud_height;

    if (hal_display_init_layer_ex(&p->drm, HAL_DISPLAY_LAYER_VIDEO,
                                  p->width, p->height,
                                  HAL_DISPLAY_LAYER_MODE_MB32_NV12, 16) < 0)
        goto fail;

    if (hal_display_init_layer(&p->drm, HAL_DISPLAY_LAYER_UI,
                               p->width, p->height,
                               HAL_DISPLAY_LAYER_MODE_RGB565) < 0)
        goto fail;

    if (hal_display_allocate_buffer_sized(&p->drm, HAL_DISPLAY_LAYER_UI,
                                          p->width, p->height, &p->menu_bufs[0]) < 0 ||
        hal_display_allocate_buffer_sized(&p->drm, HAL_DISPLAY_LAYER_UI,
                                          p->width, p->height, &p->menu_bufs[1]) < 0 ||
        hal_display_allocate_buffer_sized(&p->drm, HAL_DISPLAY_LAYER_UI,
                                          p->width, p->hud_height, &p->hud_bufs[0]) < 0 ||
        hal_display_allocate_buffer_sized(&p->drm, HAL_DISPLAY_LAYER_UI,
                                          p->width, p->hud_height, &p->hud_bufs[1]) < 0)
        goto fail;

    if (p->menu_bufs[0].pitch != (uint32_t)p->width * 2 ||
        p->hud_bufs[0].pitch != (uint32_t)p->width * 2)
        goto fail;

    lv_init();
    lv_tick_set_cb(tick_ms);

    p->menu_disp = lv_display_create(p->width, p->height);
    p->hud_disp = lv_display_create(p->width, p->hud_height);
    if (!p->menu_disp || !p->hud_disp)
        goto fail;

    lv_display_set_color_format(p->menu_disp, LV_COLOR_FORMAT_RGB565);
    lv_display_set_user_data(p->menu_disp, p);
    lv_display_set_flush_cb(p->menu_disp, menu_flush_cb);
    lv_display_set_buffers(p->menu_disp, p->menu_bufs[0].vaddr, p->menu_bufs[1].vaddr,
                           (size_t)p->width * (size_t)p->height * 2,
                           LV_DISPLAY_RENDER_MODE_DIRECT);

    lv_display_set_color_format(p->hud_disp, LV_COLOR_FORMAT_RGB565);
    lv_display_set_user_data(p->hud_disp, p);
    lv_display_set_flush_cb(p->hud_disp, hud_flush_cb);
    lv_display_set_buffers(p->hud_disp, p->hud_bufs[0].vaddr, p->hud_bufs[1].vaddr,
                           (size_t)p->width * (size_t)p->hud_height * 2,
                           LV_DISPLAY_RENDER_MODE_DIRECT);

    if (hal_input_init(&p->input) <= 0)
        goto fail;

    p->active_surface = WP_UI_MENU;
    lv_display_set_default(p->menu_disp);
    return true;

fail:
    wp_platform_destroy(p);
    return false;
}

void wp_platform_set_surface(wp_platform_t *p, wp_ui_surface_t surface)
{
    if (p->active_surface == surface)
        return;
    p->active_surface = surface;
    if (surface == WP_UI_NONE) {
        hal_display_disable_layer_sync(&p->drm, HAL_DISPLAY_LAYER_UI);
    } else if (surface == WP_UI_MENU) {
        lv_display_set_default(p->menu_disp);
        lv_obj_invalidate(lv_display_get_screen_active(p->menu_disp));
    } else if (surface == WP_UI_HUD) {
        lv_display_set_default(p->hud_disp);
        lv_obj_invalidate(lv_display_get_screen_active(p->hud_disp));
    }
}

bool wp_platform_read_key(wp_platform_t *p, hal_input_event_t *ev)
{
    return hal_input_next_event(&p->input, ev);
}

void wp_platform_destroy(wp_platform_t *p)
{
    hal_input_destroy(&p->input);
    if (p->menu_disp)
        lv_display_delete(p->menu_disp);
    if (p->hud_disp)
        lv_display_delete(p->hud_disp);
    for (int i = 0; i < 2; i++) {
        if (p->menu_bufs[i].vaddr)
            hal_display_free_buffer(&p->drm, HAL_DISPLAY_LAYER_UI, &p->menu_bufs[i]);
        if (p->hud_bufs[i].vaddr)
            hal_display_free_buffer(&p->drm, HAL_DISPLAY_LAYER_UI, &p->hud_bufs[i]);
    }
    hal_display_destroy(&p->drm);
    memset(p, 0, sizeof(*p));
}
