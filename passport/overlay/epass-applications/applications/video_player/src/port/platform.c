#include "platform.h"
#include "config.h"
#include "utils/log.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static uint32_t tick_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)((uint64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

static void flush_cb(lv_display_t *display, const lv_area_t *area, uint8_t *pixels)
{
    (void)area;
    vp_platform_t *platform = lv_display_get_user_data(display);
    if(lv_display_flush_is_last(display)) {
        int idx = (pixels == platform->bar_buffers[1].vaddr) ? 1 : 0;
        platform->last_flushed = idx;
        /* 同步 mount 与显示线程的每 vsync commit 由 commit_mutex 串行，
         * UI 条帧率低，不走 display_queue 免记账 */
        if(platform->ui_height)
            hal_display_mount_layer_rect(&platform->drm, HAL_DISPLAY_LAYER_UI,
                0, platform->height - platform->ui_height, &platform->bar_buffers[idx],
                platform->width, platform->ui_height, platform->width, platform->ui_height);
    }
    lv_display_flush_ready(display);
}

enum {
    PROBE_OFF, PROBE_STATIC, PROBE_FLIP, PROBE_PHASES,
    PROBE_PHASE_MS = 18000, PROBE_FLIP_MS = 33,
    PROBE_WIDTH = 16, PROBE_HEIGHT = 4,
};

static void probe_mount(vp_platform_t *platform)
{
    int x = platform->probe_phase == PROBE_STATIC ? 0 : platform->width - PROBE_WIDTH;
    int y = platform->height - PROBE_HEIGHT;
    if (hal_display_mount_layer(&platform->drm, HAL_DISPLAY_LAYER_UI, x, y,
                                &platform->probe_buffers[platform->probe_buffer]) < 0) {
        log_warn("display probe mount failed");
        platform->probe_enabled = false;
        hal_display_disable_layer_sync(&platform->drm, HAL_DISPLAY_LAYER_UI);
    }
}

uint32_t vp_platform_probe_tick(vp_platform_t *platform)
{
    if (!platform->probe_enabled || platform->ui_height)
        return UINT32_MAX;
    uint32_t now = tick_ms();
    int phase = ((now - platform->probe_start_ms) / PROBE_PHASE_MS) % PROBE_PHASES;
    if (phase != platform->probe_phase) {
        platform->probe_phase = phase;
        platform->probe_buffer = 0;
        platform->probe_next_flip_ms = now + PROBE_FLIP_MS;
        static const char *const names[] = {"OFF", "STATIC left", "FLIP right"};
        log_info("display probe t=%u phase=%s", now, names[phase]);
        if (phase == PROBE_OFF)
            hal_display_disable_layer_sync(&platform->drm, HAL_DISPLAY_LAYER_UI);
        else
            probe_mount(platform);
    } else if (phase == PROBE_FLIP && (int32_t)(now - platform->probe_next_flip_ms) >= 0) {
        platform->probe_next_flip_ms += PROBE_FLIP_MS;
        if ((int32_t)(now - platform->probe_next_flip_ms) >= 0)
            platform->probe_next_flip_ms = now + PROBE_FLIP_MS;
        platform->probe_buffer ^= 1;
        probe_mount(platform);
    }
    if (!platform->probe_enabled || phase != PROBE_FLIP)
        return UINT32_MAX;
    int32_t wait = (int32_t)(platform->probe_next_flip_ms - tick_ms());
    return wait > 0 ? (uint32_t)wait : 1;
}

static void probe_init(vp_platform_t *platform)
{
    FILE *config = fopen("/sd/video/display-test.txt", "r");
    if (!config)
        return;
    char mode[16] = {0};
    (void)fscanf(config, "%15s", mode);
    fclose(config);
    if (strcmp(mode, "decode") == 0) {
        log_info("decode timing probe: no periodic UI commits in fullscreen");
        return;
    }
    for (unsigned i = 0; i < 2; ++i) {
        hal_buffer_t *buffer = &platform->probe_buffers[i];
        if (hal_display_allocate_buffer_sized(&platform->drm, HAL_DISPLAY_LAYER_UI,
                                               PROBE_WIDTH, PROBE_HEIGHT, buffer) < 0) {
            log_warn("display probe buffer unavailable");
            return;
        }
        memset(buffer->vaddr, 0, buffer->size);
    }
    platform->probe_enabled = true;
    platform->probe_phase = -1;
    platform->probe_start_ms = tick_ms();
    log_info("display probe enabled: 18s OFF, 18s STATIC left, 18s FLIP right");
}

bool vp_platform_init(vp_platform_t *platform)
{
    memset(platform, 0, sizeof(*platform));
    if(hal_display_init(&platform->drm) < 0) return false;
    platform->width = platform->drm.conn->modes[0].hdisplay;
    platform->height = platform->drm.conn->modes[0].vdisplay;

    platform->bar_width = platform->width;
    platform->bar_height = VP_BAR_HEIGHT_REF * platform->width / VP_BAR_WIDTH_REF;

    /* 视频层的 display/free 队列在 init_layer 里创建，mediaplayer 依赖。
     * free 队列深度须 ≥ 全部在飞帧：capture 上限 + 平滑 ring + 跨会话残留 curr。
     * 用 _ex 显式传，别吃 hal 默认值——capture 预算调大时这里跟着 config.h 走。 */
    if(hal_display_init_layer_ex(&platform->drm, HAL_DISPLAY_LAYER_VIDEO,
                                 platform->width, platform->height,
                                 HAL_DISPLAY_LAYER_MODE_MB32_NV12,
                                 VDEC_CAPTURE_BUF_MAX_SMALL + MP_SMOOTH_BUFS_MAX + 4) < 0)
        goto fail;
    if(hal_display_init_layer(&platform->drm, HAL_DISPLAY_LAYER_UI,
                              platform->width, platform->height,
                              HAL_DISPLAY_LAYER_MODE_RGB565) < 0 ||
       hal_display_allocate_buffer(&platform->drm, HAL_DISPLAY_LAYER_UI,
                                   &platform->bar_buffers[0]) < 0 ||
       hal_display_allocate_buffer(&platform->drm, HAL_DISPLAY_LAYER_UI,
                                   &platform->bar_buffers[1]) < 0)
        goto fail;
    // DIRECT 模式让 LVGL 直接画进两块显存,零拷贝翻页需要行距与画面宽度紧密对齐
    if(platform->bar_buffers[0].pitch != (uint32_t)platform->bar_width * 2)
        goto fail;

    lv_init();
    lv_tick_set_cb(tick_ms);
    platform->display = lv_display_create(platform->width, platform->height);
    if(!platform->display) goto fail;
    lv_display_set_color_format(platform->display, LV_COLOR_FORMAT_RGB565);
    size_t bytes = (size_t)platform->width * platform->height * 2;
    lv_display_set_user_data(platform->display, platform);
    lv_display_set_flush_cb(platform->display, flush_cb);
    lv_display_set_buffers(platform->display, platform->bar_buffers[0].vaddr,
                           platform->bar_buffers[1].vaddr, bytes,
                           LV_DISPLAY_RENDER_MODE_DIRECT);

    if(hal_input_init(&platform->input) <= 0) goto fail;
    probe_init(platform);
    return true;
fail:
    vp_platform_destroy(platform);
    return false;
}

bool vp_platform_read_key_event(vp_platform_t *platform, vp_key_event_t *ev)
{
    hal_input_event_t hev;
    if(!hal_input_next_event(&platform->input, &hev)) return false;
    switch(hev.key) {
    case HAL_KEY_1: ev->key = VP_KEY_PREV; break;
    case HAL_KEY_2: ev->key = VP_KEY_NEXT; break;
    case HAL_KEY_3: ev->key = VP_KEY_ENTER; break;
    default:        ev->key = VP_KEY_BACK; break;
    }
    ev->pressed = hev.pressed;
    ev->repeat = hev.repeat;
    return true;
}

void vp_platform_show_ui(vp_platform_t *platform, int height)
{
    if (platform->ui_height == height)
        return;
    platform->ui_height = height;
    if (platform->probe_enabled)
        log_info("display probe t=%u ui_height=%d", tick_ms(), height);
    if (!height) {
        if (platform->probe_enabled) {
            platform->probe_start_ms = tick_ms();
            platform->probe_phase = -1;
            vp_platform_probe_tick(platform);
        } else {
            hal_display_disable_layer_sync(&platform->drm, HAL_DISPLAY_LAYER_UI);
        }
    } else {
        lv_obj_invalidate(lv_display_get_screen_active(platform->display));
        lv_refr_now(platform->display);
    }
}

void vp_platform_destroy(vp_platform_t *platform)
{
    hal_input_destroy(&platform->input);
    if(platform->display) lv_display_delete(platform->display);
    if (platform->probe_buffers[0].vaddr || platform->probe_buffers[1].vaddr)
        hal_display_disable_layer_sync(&platform->drm, HAL_DISPLAY_LAYER_UI);
    for (unsigned i = 0; i < 2; ++i) {
        if (platform->probe_buffers[i].vaddr)
            hal_display_free_buffer(&platform->drm, HAL_DISPLAY_LAYER_UI, &platform->probe_buffers[i]);
    }
    if(platform->bar_buffers[0].vaddr)
        hal_display_free_buffer(&platform->drm, HAL_DISPLAY_LAYER_UI,
                                &platform->bar_buffers[0]);
    if(platform->bar_buffers[1].vaddr)
        hal_display_free_buffer(&platform->drm, HAL_DISPLAY_LAYER_UI,
                                &platform->bar_buffers[1]);
    hal_display_destroy(&platform->drm);
    memset(platform, 0, sizeof(*platform));
}
