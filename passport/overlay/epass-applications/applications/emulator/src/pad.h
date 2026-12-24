#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "systems.h"

/*
 * Pure virtual-gamepad state. It has no platform, UI, or core dependencies.
 *
 * Physical intent enters as:
 *   prev/next     : focus move (button press or front-end repeat)
 *   confirm_down  : current physical KEY_3 level
 *   back_pressed  : physical KEY_4 rising edge
 * and leaves as:
 *   buttons_out   : bitset of emu_button_t currently pressed in the core
 *   back_requested: caller should open the pause menu and release core input
 *
 * At most one virtual button is pressed at once. Holding confirm keeps that
 * button at level 1; it never re-triggers focus or menu navigation.
 */
typedef struct {
    uint16_t present_mask;  /* enabled emu_button_t bits */
    emu_button_t focus;     /* highlighted virtual button */
    bool pressing;          /* focus is currently held through confirm */
    bool confirm_down;      /* last raw confirm level seen by this pad */
    uint16_t buttons;       /* last output bitset */
} emu_pad_t;

/* Initial focus is A when available, otherwise the first enabled button. */
bool emu_pad_init(emu_pad_t *pad, uint16_t present_mask);

/* Call every input poll (also while a menu is open if confirm is down). */
void emu_pad_update(emu_pad_t *pad, bool prev, bool next, bool confirm_down,
                    bool back_pressed, uint16_t *buttons_out,
                    bool *back_requested);

/* Drop the held virtual button without forgetting the raw confirm level.
 * If physical KEY_3 is still down, it must be released before it can press
 * another virtual button. */
void emu_pad_release(emu_pad_t *pad);

/* Re-baseline confirm level after changing app state. Never presses a key. */
void emu_pad_sync(emu_pad_t *pad, bool confirm_down);
