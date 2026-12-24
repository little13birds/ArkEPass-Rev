#include "pad.h"

#include <stdio.h>
#include <stdlib.h>

static int failures;

#define CHECK(expr)                                                            \
    do {                                                                       \
        if (!(expr)) {                                                         \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr);    \
            ++failures;                                                        \
        }                                                                      \
    } while (0)

static void tap_confirm(emu_pad_t *pad, bool *back)
{
    uint16_t buttons = 0xffff;
    bool back_req = false;
    emu_pad_update(pad, false, false, true, false, &buttons, &back_req);
    CHECK(!back_req);
    CHECK(buttons == pad->buttons);
    CHECK(buttons != 0);
    emu_pad_update(pad, false, false, false, false, &buttons, &back_req);
    CHECK(!back_req);
    CHECK(buttons == 0);
    if (back)
        *back = false;
}

int main(void)
{
    emu_pad_t pad;
    uint16_t buttons = 0;
    bool back = false;

    CHECK(!emu_pad_init(NULL, EMU_BUTTONS_FIRST_ROUND));
    CHECK(!emu_pad_init(&pad, 0));
    CHECK(!emu_pad_init(&pad, (uint16_t)(EMU_BUTTON_BIT(EMU_BUTTON_A) |
                                         EMU_BUTTON_BIT(EMU_BUTTON_COUNT))));
    CHECK(!emu_pad_init(&pad, 0xffff));

    /* First-round systems: A is initial focus, L/R are skipped. */
    CHECK(emu_pad_init(&pad, EMU_BUTTONS_FIRST_ROUND));
    CHECK(pad.focus == EMU_BUTTON_A);
    CHECK(pad.buttons == 0 && !pad.pressing);

    const emu_button_t forward[] = {
        EMU_BUTTON_SELECT, EMU_BUTTON_START, EMU_BUTTON_UP, EMU_BUTTON_RIGHT,
        EMU_BUTTON_DOWN, EMU_BUTTON_LEFT, EMU_BUTTON_B, EMU_BUTTON_A,
    };
    for (size_t i = 0; i < sizeof(forward) / sizeof(forward[0]); ++i) {
        emu_pad_update(&pad, false, true, false, false, &buttons, &back);
        CHECK(!back && buttons == 0);
        CHECK(pad.focus == forward[i]);
    }
    const emu_button_t backward[] = {
        EMU_BUTTON_B, EMU_BUTTON_LEFT, EMU_BUTTON_DOWN, EMU_BUTTON_RIGHT,
        EMU_BUTTON_UP, EMU_BUTTON_START, EMU_BUTTON_SELECT, EMU_BUTTON_A,
    };
    for (size_t i = 0; i < sizeof(backward) / sizeof(backward[0]); ++i) {
        emu_pad_update(&pad, true, false, false, false, &buttons, &back);
        CHECK(!back && buttons == 0);
        CHECK(pad.focus == backward[i]);
    }

    /* A press starts on the rising edge and stays at a continuous level. */
    emu_pad_update(&pad, false, false, true, false, &buttons, &back);
    CHECK(!back && pad.pressing && buttons == EMU_BUTTON_BIT(EMU_BUTTON_A));
    emu_pad_update(&pad, true, true, true, false, &buttons, &back);
    CHECK(!back && pad.pressing && pad.focus == EMU_BUTTON_A);
    CHECK(buttons == EMU_BUTTON_BIT(EMU_BUTTON_A));
    emu_pad_update(&pad, false, false, true, false, &buttons, &back);
    CHECK(pad.pressing && buttons == EMU_BUTTON_BIT(EMU_BUTTON_A));
    emu_pad_update(&pad, false, false, false, false, &buttons, &back);
    CHECK(!pad.pressing && buttons == 0);

    /* Focus moves again after release; holding is still one virtual key. */
    emu_pad_update(&pad, false, true, false, false, &buttons, &back);
    CHECK(pad.focus == EMU_BUTTON_SELECT && buttons == 0);
    emu_pad_update(&pad, false, false, true, false, &buttons, &back);
    CHECK(pad.pressing && buttons == EMU_BUTTON_BIT(EMU_BUTTON_SELECT));
    emu_pad_update(&pad, false, false, false, false, &buttons, &back);
    CHECK(!pad.pressing && buttons == 0);

    /* Release/suspend forgets the virtual hold but not the physical level. */
    emu_pad_update(&pad, false, true, false, false, &buttons, &back);
    CHECK(pad.focus == EMU_BUTTON_START);
    emu_pad_update(&pad, false, false, true, false, &buttons, &back);
    CHECK(buttons == EMU_BUTTON_BIT(EMU_BUTTON_START));
    emu_pad_release(&pad);
    CHECK(!pad.pressing && pad.buttons == 0);
    emu_pad_update(&pad, true, false, true, false, &buttons, &back);
    CHECK(buttons == 0 && !pad.pressing && pad.focus == EMU_BUTTON_START);
    emu_pad_update(&pad, false, false, false, false, &buttons, &back);
    CHECK(buttons == 0);
    emu_pad_update(&pad, false, false, true, false, &buttons, &back);
    CHECK(pad.pressing && buttons == EMU_BUTTON_BIT(EMU_BUTTON_START));

    /* KEY_4 while holding releases the core button and requests the menu. */
    back = false;
    emu_pad_update(&pad, false, false, true, true, &buttons, &back);
    CHECK(back && buttons == 0 && !pad.pressing);
    back = false;
    emu_pad_update(&pad, true, true, true, false, &buttons, &back);
    CHECK(!back && buttons == 0 && !pad.pressing);
    CHECK(pad.focus == EMU_BUTTON_START);
    emu_pad_update(&pad, false, false, false, false, &buttons, &back);
    emu_pad_update(&pad, false, false, true, false, &buttons, &back);
    CHECK(pad.pressing && buttons == EMU_BUTTON_BIT(EMU_BUTTON_START));
    emu_pad_update(&pad, false, false, false, false, &buttons, &back);

    /* Sync is the anti-phantom-press boundary for menu/ROM selection. */
    emu_pad_sync(&pad, true);
    CHECK(!pad.pressing && pad.buttons == 0);
    emu_pad_update(&pad, false, false, true, false, &buttons, &back);
    CHECK(!pad.pressing && buttons == 0);
    emu_pad_update(&pad, false, false, false, false, &buttons, &back);
    emu_pad_update(&pad, false, false, true, false, &buttons, &back);
    CHECK(pad.pressing && buttons == EMU_BUTTON_BIT(pad.focus));
    emu_pad_update(&pad, false, false, false, false, &buttons, &back);

    /* The superset already supports GBA's ten buttons. */
    uint16_t gba_mask = (uint16_t)(EMU_BUTTONS_FIRST_ROUND |
                                   EMU_BUTTON_BIT(EMU_BUTTON_L) |
                                   EMU_BUTTON_BIT(EMU_BUTTON_R));
    CHECK(emu_pad_init(&pad, gba_mask));
    CHECK(pad.focus == EMU_BUTTON_A);
    emu_pad_update(&pad, false, true, false, false, &buttons, &back);
    CHECK(pad.focus == EMU_BUTTON_L);
    emu_pad_update(&pad, false, true, false, false, &buttons, &back);
    CHECK(pad.focus == EMU_BUTTON_R);
    emu_pad_update(&pad, false, true, false, false, &buttons, &back);
    CHECK(pad.focus == EMU_BUTTON_SELECT);
    emu_pad_update(&pad, true, false, false, false, &buttons, &back);
    CHECK(pad.focus == EMU_BUTTON_R);

    /* A mask with only one button still works and never loses focus. */
    CHECK(emu_pad_init(&pad, EMU_BUTTON_BIT(EMU_BUTTON_B)));
    CHECK(pad.focus == EMU_BUTTON_B);
    emu_pad_update(&pad, true, true, false, false, &buttons, &back);
    CHECK(pad.focus == EMU_BUTTON_B);
    emu_pad_update(&pad, false, false, true, false, &buttons, &back);
    CHECK(buttons == EMU_BUTTON_BIT(EMU_BUTTON_B));
    tap_confirm(&pad, &back);

    /* Defensive calls with no output pointers still update safely. */
    emu_pad_update(&pad, false, false, true, false, NULL, NULL);
    CHECK(pad.pressing && pad.buttons == EMU_BUTTON_BIT(EMU_BUTTON_B));
    emu_pad_update(&pad, false, false, false, false, NULL, NULL);
    emu_pad_update(NULL, false, false, true, false, &buttons, &back);
    CHECK(buttons == 0);

    if (failures) {
        fprintf(stderr, "test_pad: %d failure(s)\n", failures);
        return EXIT_FAILURE;
    }
    printf("test_pad: PASS\n");
    return EXIT_SUCCESS;
}
