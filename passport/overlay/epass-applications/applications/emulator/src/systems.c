#include "systems.h"

#include <ctype.h>
#include <stddef.h>
#include <string.h>

/* These ids come from the libretro joystick ABI; keeping them here avoids
 * leaking any libretro types into the virtual-pad or app modules. */
enum {
    RETRO_ID_B = 0,
    RETRO_ID_Y = 1,
    RETRO_ID_SELECT = 2,
    RETRO_ID_START = 3,
    RETRO_ID_UP = 4,
    RETRO_ID_DOWN = 5,
    RETRO_ID_LEFT = 6,
    RETRO_ID_RIGHT = 7,
    RETRO_ID_A = 8,
    RETRO_ID_L = 10,
    RETRO_ID_R = 11
};

#define RETRO_MAP_GB_NES                                                     \
    {                                                                        \
        [EMU_BUTTON_UP] = RETRO_ID_UP,                                       \
        [EMU_BUTTON_RIGHT] = RETRO_ID_RIGHT,                                 \
        [EMU_BUTTON_DOWN] = RETRO_ID_DOWN,                                   \
        [EMU_BUTTON_LEFT] = RETRO_ID_LEFT,                                   \
        [EMU_BUTTON_B] = RETRO_ID_B,                                         \
        [EMU_BUTTON_A] = RETRO_ID_A,                                         \
        [EMU_BUTTON_L] = RETRO_ID_L,                                         \
        [EMU_BUTTON_R] = RETRO_ID_R,                                         \
        [EMU_BUTTON_SELECT] = RETRO_ID_SELECT,                               \
        [EMU_BUTTON_START] = RETRO_ID_START,                                 \
    }

static const emu_system_t systems[EMU_SYSTEM_COUNT] = {
    [EMU_SYSTEM_GB] = {
        .id = EMU_SYSTEM_GB,
        .name = "GAME BOY / COLOR",
        .subtitle = "GB / GBC  -  GAMBATTE",
        .folder = "gb",
        .core_file = "gambatte_libretro.so",
        .extensions = {".gb", ".gbc", ".dmg", NULL},
        .buttons = EMU_BUTTONS_FIRST_ROUND,
        .retro_id = RETRO_MAP_GB_NES,
    },
    [EMU_SYSTEM_NES] = {
        .id = EMU_SYSTEM_NES,
        .name = "NES / FAMICOM",
        .subtitle = "NES  -  QUICKNES",
        .folder = "nes",
        .core_file = "quicknes_libretro.so",
        .extensions = {".nes", NULL},
        .buttons = EMU_BUTTONS_FIRST_ROUND,
        .retro_id = RETRO_MAP_GB_NES,
    },
    [EMU_SYSTEM_GBA] = {
        .id = EMU_SYSTEM_GBA,
        .name = "GAME BOY ADVANCE",
        .subtitle = "GBA  -  gpSP",
        .folder = "gba",
        .core_file = "gpsp_libretro.so",
        .extensions = {".gba", NULL},
        .buttons = (uint16_t)(EMU_BUTTONS_FIRST_ROUND |
                              EMU_BUTTON_BIT(EMU_BUTTON_L) |
                              EMU_BUTTON_BIT(EMU_BUTTON_R)),
        .retro_id = RETRO_MAP_GB_NES,
    },
};

static const char *const button_labels[EMU_BUTTON_COUNT] = {
    [EMU_BUTTON_UP] = "UP",
    [EMU_BUTTON_RIGHT] = "RIGHT",
    [EMU_BUTTON_DOWN] = "DOWN",
    [EMU_BUTTON_LEFT] = "LEFT",
    [EMU_BUTTON_B] = "B",
    [EMU_BUTTON_A] = "A",
    [EMU_BUTTON_L] = "L",
    [EMU_BUTTON_R] = "R",
    [EMU_BUTTON_SELECT] = "SELECT",
    [EMU_BUTTON_START] = "START",
};

const emu_system_t *emu_system_get(unsigned index)
{
    return index < EMU_SYSTEM_COUNT ? &systems[index] : NULL;
}

const char *emu_button_label(emu_button_t button)
{
    if ((unsigned)button >= EMU_BUTTON_COUNT)
        return "?";
    return button_labels[button];
}

bool emu_system_accept(const emu_system_t *system, const char *filename)
{
    if (!system || !filename)
        return false;
    const char *dot = strrchr(filename, '.');
    if (!dot || dot == filename)
        return false;
    for (size_t i = 0; system->extensions[i]; ++i) {
        const char *ext = system->extensions[i];
        size_t j = 0;
        for (; ext[j] && dot[j]; ++j) {
            if (tolower((unsigned char)ext[j]) !=
                tolower((unsigned char)dot[j]))
                break;
        }
        if (!ext[j] && !dot[j])
            return true;
    }
    return false;
}
