#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "audio.h"
#include "core.h"
#include "epass_game.h"
#include "pad.h"
#include "roms.h"
#include "systems.h"

typedef enum {
    EMU_APP_SYSTEMS = 0,
    EMU_APP_ROMS,
    EMU_APP_PLAYING,
    EMU_APP_MENU,
    EMU_APP_ERROR
} emu_app_mode_t;

typedef struct {
    bool prev;            /* physical KEY_1 pressed/repeated */
    bool next;            /* physical KEY_2 pressed/repeated */
    bool confirm_pressed; /* physical KEY_3 rising edge */
    bool confirm_down;    /* physical KEY_3 current level */
    bool back_pressed;    /* physical KEY_4 rising edge */
} emu_app_input_t;

typedef struct {
    emu_app_mode_t mode;
    bool running;

    char rom_root[256];
    char core_dir[512];

    unsigned system_index;
    emu_rom_list_t roms;
    bool roms_opened;
    int roms_error;
    size_t rom_selected;
    size_t rom_scroll;

    emu_core_t *core;
    emu_audio_t *audio;
    emu_pad_t pad;
    unsigned menu_selected;

    char error[256];

    /* Cached static play-screen chrome; allocated lazily in render. */
    uint16_t *chrome_cache;
    bool chrome_valid;
    /* DRM double-buffer addresses that already contain the valid chrome. */
    const uint16_t *chrome_fbs[2];
    unsigned chrome_fb_count;
} emu_app_t;

bool emu_app_init(emu_app_t *app, const char *rom_root, const char *core_dir);
void emu_app_deinit(emu_app_t *app);

/* Feed one poll of physical intent. Returns true when the visible app state
 * changed. Call every poll, including when no frame is due. */
bool emu_app_input(emu_app_t *app, const emu_app_input_t *input);

/* Advance the active core by one frame (only in PLAYING). */
bool emu_app_run_frame(emu_app_t *app);

void emu_app_render(emu_app_t *app, game_framebuffer_t *fb);
double emu_app_fps(const emu_app_t *app);

const emu_system_t *emu_app_system(const emu_app_t *app);
