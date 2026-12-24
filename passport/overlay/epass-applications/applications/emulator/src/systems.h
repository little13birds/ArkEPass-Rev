#pragma once

#include <stdbool.h>
#include <stdint.h>

/*
 * Platform-neutral virtual-pad buttons, in the fixed focus cycle order.
 * L/R are present in the superset but not enabled by the first-round systems.
 */
typedef enum {
    EMU_BUTTON_UP = 0,
    EMU_BUTTON_RIGHT,
    EMU_BUTTON_DOWN,
    EMU_BUTTON_LEFT,
    EMU_BUTTON_B,
    EMU_BUTTON_A,
    EMU_BUTTON_L,
    EMU_BUTTON_R,
    EMU_BUTTON_SELECT,
    EMU_BUTTON_START,
    EMU_BUTTON_COUNT
} emu_button_t;

#define EMU_BUTTON_BIT(button) ((uint16_t)(1u << (button)))
#define EMU_BUTTONS_VALID ((uint16_t)((1u << EMU_BUTTON_COUNT) - 1u))
#define EMU_BUTTONS_FIRST_ROUND                                                \
    (EMU_BUTTON_BIT(EMU_BUTTON_UP) | EMU_BUTTON_BIT(EMU_BUTTON_RIGHT) |        \
     EMU_BUTTON_BIT(EMU_BUTTON_DOWN) | EMU_BUTTON_BIT(EMU_BUTTON_LEFT) |       \
     EMU_BUTTON_BIT(EMU_BUTTON_B) | EMU_BUTTON_BIT(EMU_BUTTON_A) |             \
     EMU_BUTTON_BIT(EMU_BUTTON_SELECT) | EMU_BUTTON_BIT(EMU_BUTTON_START))

typedef enum {
    EMU_SYSTEM_GB = 0,
    EMU_SYSTEM_NES,
    EMU_SYSTEM_GBA,
    EMU_SYSTEM_COUNT
} emu_system_id_t;

typedef struct {
    emu_system_id_t id;
    const char *name;        /* header / system-list title */
    const char *subtitle;    /* system-list subtitle, ASCII only */
    const char *folder;      /* ROM folder below the shared rom root */
    const char *core_file;   /* core shared module in the executable dir */
    const char *extensions[4]; /* lower-case, leading dot; NULL terminated */
    uint16_t buttons;        /* enabled emu_button_t bits */
    uint8_t retro_id[EMU_BUTTON_COUNT]; /* libretro joypad id per virtual button */
} emu_system_t;

const emu_system_t *emu_system_get(unsigned index);
const char *emu_button_label(emu_button_t button);

/* True when filename has one of the system's extensions (case-insensitive). */
bool emu_system_accept(const emu_system_t *system, const char *filename);
