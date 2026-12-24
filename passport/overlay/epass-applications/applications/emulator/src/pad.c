#include "pad.h"

#include <stddef.h>

static emu_button_t first_enabled(uint16_t mask)
{
    for (unsigned i = 0; i < EMU_BUTTON_COUNT; ++i) {
        if (mask & EMU_BUTTON_BIT(i))
            return (emu_button_t)i;
    }
    return EMU_BUTTON_UP; /* unreachable for a valid mask */
}

static emu_button_t step_focus(uint16_t mask, emu_button_t focus, int direction)
{
    unsigned i = (unsigned)focus;
    for (unsigned n = 0; n < EMU_BUTTON_COUNT; ++n) {
        i = (i + EMU_BUTTON_COUNT + direction) % EMU_BUTTON_COUNT;
        if (mask & EMU_BUTTON_BIT(i))
            return (emu_button_t)i;
    }
    return focus;
}

bool emu_pad_init(emu_pad_t *pad, uint16_t present_mask)
{
    if (!pad)
        return false;
    *pad = (emu_pad_t){0};
    if (!present_mask || (present_mask & (uint16_t)~EMU_BUTTONS_VALID))
        return false;
    pad->present_mask = present_mask;
    pad->focus = (present_mask & EMU_BUTTON_BIT(EMU_BUTTON_A))
                     ? EMU_BUTTON_A
                     : first_enabled(present_mask);
    return true;
}

void emu_pad_release(emu_pad_t *pad)
{
    if (!pad)
        return;
    pad->pressing = false;
    pad->buttons = 0;
}

void emu_pad_sync(emu_pad_t *pad, bool confirm_down)
{
    if (!pad)
        return;
    pad->pressing = false;
    pad->buttons = 0;
    pad->confirm_down = confirm_down;
}

void emu_pad_update(emu_pad_t *pad, bool prev, bool next, bool confirm_down,
                    bool back_pressed, uint16_t *buttons_out,
                    bool *back_requested)
{
    if (buttons_out)
        *buttons_out = 0;
    if (back_requested)
        *back_requested = false;
    if (!pad || !pad->present_mask)
        return;

    const bool was_down = pad->confirm_down;
    pad->confirm_down = confirm_down;

    if (back_pressed) {
        /* KEY_4 is front-end input only; never forward it to the core. */
        emu_pad_release(pad);
        if (back_requested)
            *back_requested = true;
    } else if (confirm_down) {
        if (!was_down)
            pad->pressing = true;
        if (pad->pressing)
            pad->buttons = EMU_BUTTON_BIT(pad->focus);
        else
            pad->buttons = 0; /* still held from before a release/sync */
    } else {
        pad->pressing = false;
        pad->buttons = 0;
        if (prev)
            pad->focus = step_focus(pad->present_mask, pad->focus, -1);
        if (next)
            pad->focus = step_focus(pad->present_mask, pad->focus, +1);
    }

    if (buttons_out)
        *buttons_out = pad->buttons;
}
