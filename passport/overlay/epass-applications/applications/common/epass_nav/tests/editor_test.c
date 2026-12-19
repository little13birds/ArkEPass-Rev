#ifdef NDEBUG
#undef NDEBUG
#endif
#include "epass_editor.h"
#include <assert.h>
#include <limits.h>
#include <stdio.h>

static epass_editor_t editor;

static epass_edit_result_t key(hal_key_t code, bool pressed, bool repeat, uint32_t now)
{
    hal_input_event_t e = {code, pressed, repeat};
    return epass_editor_event(&editor, &e, now);
}

int main(void)
{
    epass_editor_begin(&editor, 0, 2, 2, EPASS_EDIT_CHOICE);
    assert(key(HAL_KEY_2, true, false, 1) == EPASS_EDIT_CHANGED && editor.value == 0);
    assert(key(HAL_KEY_2, true, true, 3) == EPASS_EDIT_IDLE);
    assert(epass_editor_tick(&editor, 1000) == EPASS_EDIT_IDLE);
    assert(key(HAL_KEY_2, false, false, 1100) == EPASS_EDIT_IDLE);
    assert(key(HAL_KEY_3, true, false, 1120) == EPASS_EDIT_SAVE);
    assert(key(HAL_KEY_3, false, false, 1130) == EPASS_EDIT_IDLE);

    epass_editor_begin(&editor, -1, 14, -1, EPASS_EDIT_ACCELERATE);
    key(HAL_KEY_1, true, false, 0);
    assert(editor.value == -1);
    assert(key(HAL_KEY_1, false, false, 399) == EPASS_EDIT_CHANGED && editor.value == 14);
    key(HAL_KEY_2, true, false, 400);
    assert(epass_editor_tick(&editor, 800) == EPASS_EDIT_IDLE);
    assert(key(HAL_KEY_2, false, false, 900) == EPASS_EDIT_IDLE && editor.value == 14);
    key(HAL_KEY_1, true, false, 1000);
    assert(editor.value == 13);
    assert(epass_editor_tick(&editor, 1399) == EPASS_EDIT_IDLE);
    assert(epass_editor_tick(&editor, 1400) == EPASS_EDIT_CHANGED && editor.value == 12);
    assert(epass_editor_tick(&editor, 2200) == EPASS_EDIT_CHANGED && editor.value == 10);
    assert(epass_editor_tick(&editor, 2201) == EPASS_EDIT_IDLE);
    assert(key(HAL_KEY_4, true, false, 2220) == EPASS_EDIT_CANCEL);
    assert(epass_editor_tick(&editor, 5000) == EPASS_EDIT_IDLE);

    epass_editor_begin(&editor, 0, 4, 0, EPASS_EDIT_REPEAT);
    key(HAL_KEY_2, true, false, UINT32_MAX - 199);
    assert(epass_editor_tick(&editor, 199) == EPASS_EDIT_IDLE);
    assert(epass_editor_tick(&editor, 200) == EPASS_EDIT_CHANGED && editor.value == 2);
    assert(epass_editor_tick(&editor, 2000) == EPASS_EDIT_CHANGED && editor.value == 3);
    epass_editor_begin(&editor, INT_MIN, INT_MAX, INT_MAX, EPASS_EDIT_CHOICE);
    assert(epass_editor_step(&editor, 1, false) == EPASS_EDIT_CHANGED && editor.value == INT_MIN);
    puts("editor tests passed");
}
