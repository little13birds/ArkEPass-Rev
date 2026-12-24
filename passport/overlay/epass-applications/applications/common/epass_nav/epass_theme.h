#pragma once

#include <stdint.h>

/* Unified design tokens modeled after sonix_music (RGB565-friendly neutral grays). */
enum {
    EPASS_COL_BG_HOME     = 0x242424,
    EPASS_COL_BG_LIST     = 0x181818,
    EPASS_COL_HEADER      = 0x101010,
    EPASS_COL_INFO        = 0x141414,
    EPASS_COL_DIVIDER     = 0x222222,
    EPASS_COL_ROW         = 0x202020,
    EPASS_COL_ROW_FOCUS   = 0x292929,
    EPASS_COL_TILE        = 0x303030,
    EPASS_COL_TILE_FOCUS  = 0x24354a,
    EPASS_COL_CARD        = 0x26282c,
    EPASS_COL_CARD_BORDER = 0x3e424a,
    EPASS_COL_BTN         = 0x30343a,
    EPASS_COL_BTN_ALT     = 0x343840,
    EPASS_COL_BTN_FOCUS   = 0x3584e4,
    EPASS_COL_BTN_DANGER  = 0xc0392b,
    EPASS_COL_ACCENT      = 0x9bc8ff,
    EPASS_COL_BLUE        = 0x62a0ea,
    EPASS_COL_WARN        = 0xf4b942,
    EPASS_COL_DANGER_TEXT = 0xff7878,
    EPASS_COL_TEXT        = 0xffffff,
    EPASS_COL_SUBTEXT     = 0xb6beca,
    EPASS_COL_MUTED       = 0x8c96a6,
    EPASS_COL_SCROLL      = 0x525252,
};

/* Unified 4-key timing constants (logical baseline). */
enum {
    EPASS_KEY_HOLD_MS   = 400u,
    EPASS_KEY_REPEAT_MS = 150u,
    EPASS_QUICK_HOLD_MS = 1050u,
};

static inline int epass_sx(int width, int n)
{
    return n * width / 360;
}

static inline int epass_sy(int height, int n)
{
    return n * height / 640;
}
