#include "app.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "audio_core.h"
#include "ui.h"

static void copy_str(char *dst, size_t size, const char *src)
{
    if (!dst || !size)
        return;
    if (!src)
        src = "";
    snprintf(dst, size, "%s", src);
}

const emu_system_t *emu_app_system(const emu_app_t *app)
{
    if (!app)
        return NULL;
    return emu_system_get(app->system_index);
}

static void audio_sink(void *userdata, const int16_t *stereo, size_t frames)
{
    emu_audio_push((emu_audio_t *)userdata, stereo, frames);
}

static void attach_audio(emu_app_t *app, emu_core_t *core)
{
    unsigned rate = (unsigned)(emu_core_audio_rate(core) + 0.5);
    if (!rate)
        rate = EMU_AUDIO_RATE;
    if (!app->audio) {
        app->audio = emu_audio_open(rate);
        if (!app->audio)
            return;
    } else {
        emu_audio_set_source_rate(app->audio, rate);
    }
    emu_core_set_audio_sink(core, audio_sink, app->audio);
    emu_audio_set_paused(app->audio, false);
}

bool emu_app_init(emu_app_t *app, const char *rom_root, const char *core_dir)
{
    if (!app)
        return false;
    memset(app, 0, sizeof(*app));
    copy_str(app->rom_root, sizeof(app->rom_root),
             rom_root && *rom_root ? rom_root : "/sd/roms");
    copy_str(app->core_dir, sizeof(app->core_dir),
             core_dir && *core_dir ? core_dir : ".");
    app->running = true;
    app->mode = EMU_APP_SYSTEMS;
    app->system_index = EMU_SYSTEM_GB;
    if (!emu_system_get(app->system_index))
        return false;
    return true;
}

void emu_app_deinit(emu_app_t *app)
{
    if (!app)
        return;
    if (app->audio) {
        emu_audio_set_paused(app->audio, true);
        emu_audio_close(app->audio);
        app->audio = NULL;
    }
    if (app->core)
        emu_core_close(app->core);
    app->core = NULL;
    emu_rom_list_close(&app->roms);
    free(app->chrome_cache);
    app->chrome_cache = NULL;
    app->chrome_valid = false;
}

static bool ensure_visible(emu_app_t *app)
{
    size_t count = app->roms.opened ? app->roms.files.count : 0;
    if (!count) {
        app->rom_selected = 0;
        app->rom_scroll = 0;
        return false;
    }
    if (app->rom_selected >= count)
        app->rom_selected = count - 1;
    size_t old_scroll = app->rom_scroll;
    size_t rows = UI_ROM_VISIBLE_ROWS;
    if (app->rom_selected < app->rom_scroll)
        app->rom_scroll = app->rom_selected;
    else if (app->rom_selected >= app->rom_scroll + rows)
        app->rom_scroll = app->rom_selected - rows + 1;
    size_t max_scroll = count > rows ? count - rows : 0;
    if (app->rom_scroll > max_scroll)
        app->rom_scroll = max_scroll;
    return old_scroll != app->rom_scroll;
}

static void open_rom_list(emu_app_t *app)
{
    const emu_system_t *sys = emu_app_system(app);
    emu_rom_list_close(&app->roms);
    app->roms_opened = false;
    app->roms_error = 0;
    app->rom_selected = 0;
    app->rom_scroll = 0;
    app->mode = EMU_APP_ROMS;
    if (!sys) {
        app->roms_error = EINVAL;
        return;
    }
    if (emu_rom_list_open(&app->roms, sys, app->rom_root))
        app->roms_opened = true;
    else
        app->roms_error = app->roms.error ? app->roms.error : EIO;
}

static void release_core(emu_app_t *app)
{
    if (app->audio)
        emu_audio_set_paused(app->audio, true);
    if (app->core)
        emu_core_close(app->core);
    app->core = NULL;
    app->pad = (emu_pad_t){0};
    app->chrome_valid = false;
}

static void enter_error(emu_app_t *app, const char *message)
{
    release_core(app);
    copy_str(app->error, sizeof(app->error),
             message && *message ? message : "Rom load failed");
    app->mode = EMU_APP_ERROR;
}

static bool start_selected_rom(emu_app_t *app, bool confirm_down)
{
    const emu_system_t *sys = emu_app_system(app);
    if (!sys || !app->roms_opened || !app->roms.files.count)
        return false;
    if (app->rom_selected >= app->roms.files.count)
        return false;

    char rom_path[768];
    if (!emu_rom_list_path(&app->roms, app->rom_selected, rom_path,
                           sizeof(rom_path))) {
        enter_error(app, "Cannot build path for selected ROM");
        return false;
    }
    char core_path[640];
    int n = snprintf(core_path, sizeof(core_path), "%s/%s", app->core_dir,
                     sys->core_file);
    if (n < 0 || (size_t)n >= sizeof(core_path)) {
        enter_error(app, "Core path is too long");
        return false;
    }

    char error[200];
    error[0] = '\0';
    emu_core_t *core = emu_core_open(sys, core_path, rom_path, error,
                                     sizeof(error));
    if (!core) {
        enter_error(app, error[0] ? error : "Core failed to load ROM");
        return false;
    }
    app->core = core;
    if (!emu_pad_init(&app->pad, sys->buttons)) {
        enter_error(app, "Invalid virtual pad button mask");
        return false;
    }
    attach_audio(app, core);
    /* Physical 3 selected this ROM; it must be released before it may press
     * a virtual button. This is the anti-phantom-press boundary. */
    emu_pad_sync(&app->pad, confirm_down);
    app->mode = EMU_APP_PLAYING;
    app->menu_selected = 0;
    app->chrome_valid = false;
    return true;
}

static bool handle_menus_or_lists(emu_app_t *app, const emu_app_input_t *in)
{
    bool changed = false;
    switch (app->mode) {
    case EMU_APP_SYSTEMS:
        if (in->prev) {
            app->system_index =
                (app->system_index + EMU_SYSTEM_COUNT - 1) % EMU_SYSTEM_COUNT;
            changed = true;
        }
        if (in->next) {
            app->system_index = (app->system_index + 1) % EMU_SYSTEM_COUNT;
            changed = true;
        }
        if (in->confirm_pressed) {
            open_rom_list(app);
            changed = true;
        } else if (in->back_pressed) {
            app->running = false;
            changed = true;
        }
        break;

    case EMU_APP_ROMS: {
        size_t count = app->roms.opened ? app->roms.files.count : 0;
        if (count) {
            if (in->prev) {
                app->rom_selected = (app->rom_selected + count - 1) % count;
                ensure_visible(app);
                changed = true;
            }
            if (in->next) {
                app->rom_selected = (app->rom_selected + 1) % count;
                ensure_visible(app);
                changed = true;
            }
        }
        if (in->confirm_pressed && count) {
            start_selected_rom(app, in->confirm_down);
            changed = true;
        } else if (in->back_pressed) {
            emu_rom_list_close(&app->roms);
            app->roms_opened = false;
            app->mode = EMU_APP_SYSTEMS;
            changed = true;
        }
        break;
    }

    case EMU_APP_ERROR:
        if (in->confirm_pressed || in->back_pressed) {
            app->error[0] = '\0';
            app->mode = EMU_APP_ROMS;
            changed = true;
        }
        break;

    case EMU_APP_PLAYING:
    case EMU_APP_MENU:
        break;
    }
    return changed;
}

bool emu_app_input(emu_app_t *app, const emu_app_input_t *in)
{
    if (!app || !in)
        return false;
    if (app->mode == EMU_APP_PLAYING) {
        emu_button_t old_focus = app->pad.focus;
        bool old_pressing = app->pad.pressing;
        uint16_t old_buttons = app->pad.buttons;
        uint16_t buttons = 0;
        bool back_requested = false;
        emu_pad_update(&app->pad, in->prev, in->next, in->confirm_down,
                       in->back_pressed, &buttons, &back_requested);
        bool pad_changed = old_focus != app->pad.focus ||
                           old_pressing != app->pad.pressing ||
                           old_buttons != app->pad.buttons;
        if (pad_changed)
            app->chrome_valid = false;
        if (back_requested) {
            app->mode = EMU_APP_MENU;
            app->menu_selected = UI_MENU_CONTINUE;
            app->chrome_valid = false;
            if (app->audio)
                emu_audio_set_paused(app->audio, true);
            return true;
        }
        return pad_changed;
    }

    if (app->mode != EMU_APP_MENU)
        return handle_menus_or_lists(app, in);

    /* Pause menu: core is not run and all virtual buttons are released. */
    bool changed = false;
    if (in->prev) {
        app->menu_selected =
            (app->menu_selected + UI_MENU_COUNT - 1) % UI_MENU_COUNT;
        changed = true;
    }
    if (in->next) {
        app->menu_selected = (app->menu_selected + 1) % UI_MENU_COUNT;
        changed = true;
    }
    if (in->back_pressed) {
        app->mode = EMU_APP_PLAYING;
        emu_pad_sync(&app->pad, in->confirm_down);
        app->chrome_valid = false;
        if (app->audio)
            emu_audio_set_paused(app->audio, false);
        return true;
    }
    if (!in->confirm_pressed)
        return changed;

    switch ((ui_menu_item_t)app->menu_selected) {
    case UI_MENU_CONTINUE:
        app->mode = EMU_APP_PLAYING;
        emu_pad_sync(&app->pad, in->confirm_down);
        app->chrome_valid = false;
        if (app->audio)
            emu_audio_set_paused(app->audio, false);
        return true;
    case UI_MENU_RESTART:
        emu_pad_sync(&app->pad, in->confirm_down);
        emu_core_reset(app->core);
        app->mode = EMU_APP_PLAYING;
        app->chrome_valid = false;
        if (app->audio) {
            unsigned rate = (unsigned)(emu_core_audio_rate(app->core) + 0.5);
            if (!rate)
                rate = EMU_AUDIO_RATE;
            emu_audio_set_source_rate(app->audio, rate);
            emu_audio_set_paused(app->audio, false);
        }
        return true;
    case UI_MENU_EXIT_ROM_LIST:
        release_core(app);
        app->mode = EMU_APP_ROMS;
        return true;
    case UI_MENU_EXIT_APP:
        app->running = false;
        return true;
    case UI_MENU_COUNT:
        break;
    }
    return changed;
}

bool emu_app_run_frame(emu_app_t *app)
{
    if (!app || app->mode != EMU_APP_PLAYING || !app->core)
        return false;
    emu_core_run(app->core, app->pad.buttons);
    return true;
}

double emu_app_fps(const emu_app_t *app)
{
    double fps = app && app->core ? emu_core_fps(app->core) : 0.0;
    return fps > 1.0 ? fps : 60.0;
}

static bool cache_compatible(const game_framebuffer_t *fb)
{
    return fb && fb->format == GAME_PIXEL_FORMAT_RGB565 && fb->width == UI_WIDTH &&
           fb->height == UI_HEIGHT && fb->pitch >= UI_WIDTH * 2;
}

static bool chrome_fb_known(const emu_app_t *app, const game_framebuffer_t *fb)
{
    for (unsigned i = 0; i < app->chrome_fb_count; ++i) {
        if (app->chrome_fbs[i] == (const uint16_t *)fb->pixels)
            return true;
    }
    return false;
}

static void chrome_fb_remember(emu_app_t *app, const game_framebuffer_t *fb)
{
    if (app->chrome_fb_count < 2)
        app->chrome_fbs[app->chrome_fb_count++] = (const uint16_t *)fb->pixels;
}

/* allow_reuse: when true, a buffer that already holds this exact chrome
 * generation only needs the dynamic game pixels redrawn. DRM double
 * buffering alternates two addresses, so after the first two frames the
 * steady-state path avoids the full-screen 360x640 chrome copy. Menus draw
 * temporary overlays on the buffer, so they explicitly do not reuse it. */
static void draw_play_base(emu_app_t *app, game_framebuffer_t *fb,
                           bool allow_reuse)
{
    const emu_system_t *sys = emu_app_system(app);
    if (!cache_compatible(fb) || !sys) {
        if (sys)
            ui_draw_play_chrome(fb, sys, &app->pad);
        return;
    }
    if (!app->chrome_cache) {
        app->chrome_cache = malloc((size_t)UI_WIDTH * UI_HEIGHT * 2u);
        app->chrome_valid = false;
    }
    if (app->chrome_cache && !app->chrome_valid) {
        game_framebuffer_t cache_fb = {
            .pixels = (uint32_t *)app->chrome_cache,
            .width = UI_WIDTH,
            .height = UI_HEIGHT,
            .pitch = UI_WIDTH * 2,
            .format = GAME_PIXEL_FORMAT_RGB565,
        };
        ui_draw_play_chrome(&cache_fb, sys, &app->pad);
        app->chrome_valid = true;
        app->chrome_fb_count = 0;
    }
    if (app->chrome_cache && app->chrome_valid) {
        if (!(allow_reuse && chrome_fb_known(app, fb))) {
            for (int y = 0; y < UI_HEIGHT; ++y) {
                memcpy((uint8_t *)fb->pixels + (size_t)y * fb->pitch,
                       app->chrome_cache + (size_t)y * UI_WIDTH,
                       UI_WIDTH * 2u);
            }
            if (allow_reuse)
                chrome_fb_remember(app, fb);
        }
    } else {
        ui_draw_play_chrome(fb, sys, &app->pad);
    }

    if (app->core) {
        int w = 0, h = 0, stride = 0;
        const uint16_t *pixels = emu_core_frame(app->core, &w, &h, &stride);
        if (pixels && w > 0 && h > 0)
            ui_draw_game_pixels(fb, pixels, w, h, stride);
    }
}

void emu_app_render(emu_app_t *app, game_framebuffer_t *fb)
{
    if (!app || !fb)
        return;
    switch (app->mode) {
    case EMU_APP_SYSTEMS:
        ui_draw_systems(fb, app->system_index);
        break;
    case EMU_APP_ROMS:
        ui_draw_roms(fb, emu_app_system(app), &app->roms.files,
                     app->roms_opened, app->roms_error, app->rom_selected,
                     app->rom_scroll);
        break;
    case EMU_APP_PLAYING:
        draw_play_base(app, fb, true);
        break;
    case EMU_APP_MENU:
        /* Overlay must be repainted from pristine chrome on every render. */
        app->chrome_fb_count = 0;
        draw_play_base(app, fb, false);
        ui_draw_pause_menu(fb, app->menu_selected);
        break;
    case EMU_APP_ERROR:
        ui_draw_error(fb, app->error);
        break;
    }
}
