#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "app.h"
#include "epass_game.h"
#include "epass_theme.h"

typedef struct {
    game_platform_t platform;
    emu_app_t app;
    uint64_t next_frame_us;
    bool was_playing;
    bool need_draw;
} main_ctx_t;

static uint64_t monotonic_us(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
        return 0;
    return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}

static uint32_t frame_period_us(const emu_app_t *app)
{
    double fps = emu_app_fps(app);
    long period = (long)(1000000.0 / fps + 0.5);
    if (period < 1000)
        period = 1000;
    return (uint32_t)period;
}

static bool present_frame(main_ctx_t *ctx)
{
    game_framebuffer_t fb;
    if (!game_platform_acquire_frame(&ctx->platform, &fb))
        return false;
    emu_app_render(&ctx->app, &fb);
    return game_platform_present(&ctx->platform);
}

static emu_app_input_t collect_input(const game_platform_t *platform)
{
    emu_app_input_t in;
    in.prev = game_key_pressed(platform, GAME_KEY_UP) ||
              game_key_repeated(platform, GAME_KEY_UP);
    in.next = game_key_pressed(platform, GAME_KEY_DOWN) ||
              game_key_repeated(platform, GAME_KEY_DOWN);
    in.confirm_pressed = game_key_pressed(platform, GAME_KEY_OK);
    in.confirm_down = game_key_down(platform, GAME_KEY_OK);
    in.back_pressed = game_key_pressed(platform, GAME_KEY_BACK);
    return in;
}

static bool tick(void *userdata)
{
    main_ctx_t *ctx = userdata;
    game_input_update(&ctx->platform);
    emu_app_input_t in = collect_input(&ctx->platform);
    bool changed = emu_app_input(&ctx->app, &in);
    if (!ctx->app.running)
        return false;

    uint64_t now = monotonic_us();
    bool playing = ctx->app.mode == EMU_APP_PLAYING;

    if (!playing) {
        ctx->was_playing = false;
        if (changed || ctx->need_draw) {
            if (!present_frame(ctx))
                return false;
            ctx->need_draw = false;
        }
        game_platform_idle(&ctx->platform, 20);
        return true;
    }

    if (!ctx->was_playing) {
        ctx->was_playing = true;
        ctx->next_frame_us = now;
        ctx->need_draw = false;
    }

    bool redraw = false;
    if (now >= ctx->next_frame_us) {
        uint32_t period = frame_period_us(&ctx->app);
        int ran = 0;
        /* Run late frames immediately. Cap catch-up so a slow frame or a
         * blocked DRM flip cannot spin forever; silent output lets us drop
         * excess emulated time instead of building latency. */
        while (now >= ctx->next_frame_us && ran < 2) {
            if (!emu_app_run_frame(&ctx->app))
                break;
            ctx->next_frame_us += period;
            ++ran;
            now = monotonic_us();
        }
        if (ran > 0) {
            redraw = true;
            if (now >= ctx->next_frame_us)
                ctx->next_frame_us = now + period;
        }
    }

    if (redraw) {
        if (!present_frame(ctx))
            return false;
        ctx->need_draw = false;
        now = monotonic_us();
    } else if (changed) {
        /* Input state changed before the next frame is due; keep the current
         * display cadence and let the next scheduled frame show it. */
    }

    uint64_t due = ctx->next_frame_us;
    if (now < due) {
        uint64_t wait_us = due - now;
        uint32_t wait_ms = (uint32_t)((wait_us + 999u) / 1000u);
        if (wait_ms < 1)
            wait_ms = 1;
        if (wait_ms > 20)
            wait_ms = 20;
        game_platform_idle(&ctx->platform, wait_ms);
    } else {
        game_platform_idle(&ctx->platform, 1);
    }
    return true;
}

static bool resolve_core_dir(char *out, size_t out_size)
{
    char exe[768];
    ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    if (n <= 0 || (size_t)n >= sizeof(exe))
        return false;
    exe[n] = '\0';
    char *slash = strrchr(exe, '/');
    if (!slash)
        return false;
    *slash = '\0';
    if (strlen(exe) >= out_size)
        return false;
    strcpy(out, exe);
    return true;
}

static void usage(const char *argv0)
{
    fprintf(stderr,
            "Usage: %s [--rom-root DIR] [--core-dir DIR]\n"
            "Defaults: /sd/roms and the directory of this executable.\n",
            argv0);
}

int main(int argc, char **argv)
{
    const char *rom_root = "/sd/roms";
    const char *core_dir_arg = NULL;
    char core_dir[512];

    for (int i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "--rom-root") && i + 1 < argc) {
            rom_root = argv[++i];
        } else if (!strcmp(argv[i], "--core-dir") && i + 1 < argc) {
            core_dir_arg = argv[++i];
        } else if (!strcmp(argv[i], "--help")) {
            usage(argv[0]);
            return 0;
        } else {
            usage(argv[0]);
            return 2;
        }
    }
    if (core_dir_arg) {
        snprintf(core_dir, sizeof(core_dir), "%s", core_dir_arg);
    } else if (!resolve_core_dir(core_dir, sizeof(core_dir))) {
        fprintf(stderr, "emulator: cannot resolve executable directory\n");
        return 1;
    }

    main_ctx_t *ctx = calloc(1, sizeof(*ctx));
    if (!ctx) {
        fprintf(stderr, "emulator: out of memory\n");
        return 1;
    }
    if (!emu_app_init(&ctx->app, rom_root, core_dir)) {
        fprintf(stderr, "emulator: cannot initialize application\n");
        free(ctx);
        return 1;
    }
    if (!game_platform_init(&ctx->platform)) {
        fprintf(stderr, "emulator: cannot initialize display/input\n");
        emu_app_deinit(&ctx->app);
        free(ctx);
        return 1;
    }
    game_input_set_repeat(&ctx->platform, EPASS_KEY_HOLD_MS,
                          EPASS_KEY_REPEAT_MS);
    ctx->need_draw = true;

    game_run(&ctx->platform, tick, ctx);

    game_platform_destroy(&ctx->platform);
    emu_app_deinit(&ctx->app);
    free(ctx);
    return 0;
}
