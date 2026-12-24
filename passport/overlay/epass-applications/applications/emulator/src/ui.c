#include "ui.h"

#include <stdio.h>
#include <string.h>

#include "epass_theme.h"
#include "ui_gfx.h"

/* epass_theme.h stores RGB tokens; epass_game drawing helpers take ARGB. */
static inline uint32_t col(uint32_t rgb)
{
    return 0xff000000u | rgb;
}

static void footer_two_lines(game_framebuffer_t *fb, const char *line1,
                             const char *line2)
{
    ui_gfx_fill(fb, 0, 584, UI_WIDTH, UI_HEIGHT - 584,
                col(EPASS_COL_HEADER));
    ui_text_center(fb, UI_WIDTH / 2, 592, line1, 2, col(EPASS_COL_SUBTEXT));
    ui_text_center(fb, UI_WIDTH / 2, 615, line2, 2, col(EPASS_COL_SUBTEXT));
}

void ui_draw_systems(game_framebuffer_t *fb, unsigned selected)
{
    game_draw_fill(fb, col(EPASS_COL_BG_HOME));
    ui_gfx_fill(fb, 0, 0, UI_WIDTH, 78, col(EPASS_COL_HEADER));
    ui_text_center(fb, UI_WIDTH / 2, 17, "RETRO EMULATOR", 3,
                   col(EPASS_COL_TEXT));
    ui_text_center(fb, UI_WIDTH / 2, 50, "VIRTUAL GAME PAD", 1,
                   col(EPASS_COL_MUTED));

    for (unsigned i = 0; i < EMU_SYSTEM_COUNT; ++i) {
        const emu_system_t *sys = emu_system_get(i);
        if (!sys)
            continue;
        bool active = i == selected;
        int y = 102 + (int)i * 94;
        ui_gfx_round_rect(fb, 12, y, 336, 84, 12,
                          col(active ? EPASS_COL_TILE_FOCUS : EPASS_COL_CARD),
                          col(active ? EPASS_COL_ACCENT : EPASS_COL_CARD_BORDER),
                          active ? 2 : 1);
        game_draw_text(fb, 24, y + 12, sys->name, 3,
                       col(EPASS_COL_TEXT));
        game_draw_text(fb, 24, y + 49, sys->subtitle, 2,
                       col(active ? EPASS_COL_ACCENT : EPASS_COL_SUBTEXT));
    }

    ui_text_center(fb, UI_WIDTH / 2, 404, "1 / 2 : CHOOSE SYSTEM", 2,
                   col(EPASS_COL_MUTED));
    ui_text_center(fb, UI_WIDTH / 2, 440,
                   "ON-SCREEN PAD USES PHYSICAL 3 TO PRESS", 1,
                   col(EPASS_COL_MUTED));
    footer_two_lines(fb, "1 PREV  2 NEXT", "3 OPEN  4 EXIT");
}

void ui_draw_roms(game_framebuffer_t *fb, const emu_system_t *system,
                  const epass_files_t *files, bool opened, int error,
                  size_t selected, size_t scroll)
{
    (void)error;
    game_draw_fill(fb, col(EPASS_COL_BG_LIST));
    ui_gfx_fill(fb, 0, 0, UI_WIDTH, 44, col(EPASS_COL_HEADER));
    game_draw_text(fb, 12, 15, system ? system->name : "ROM LIST", 2,
                   col(EPASS_COL_TEXT));

    size_t count = files ? files->count : 0;
    if (opened && count) {
        char counter[24];
        snprintf(counter, sizeof(counter), "%u/%u", (unsigned)(selected + 1),
                 (unsigned)count);
        int w = ui_text_width(counter, 2);
        game_draw_text(fb, UI_WIDTH - 12 - w, 15, counter, 2,
                       col(EPASS_COL_ACCENT));
    }

    if (!opened) {
        ui_text_center(fb, UI_WIDTH / 2, 214, "CANNOT READ ROM FOLDER", 2,
                       col(EPASS_COL_DANGER_TEXT));
        if (system)
            ui_text_center(fb, UI_WIDTH / 2, 250, system->folder, 2,
                           col(EPASS_COL_MUTED));
        ui_text_center(fb, UI_WIDTH / 2, 292, "CHECK SD CARD AND RETRY", 2,
                       col(EPASS_COL_SUBTEXT));
    } else if (!count) {
        char hint[64];
        char lead[16] = "NO ROMS FOUND";
        ui_text_center(fb, UI_WIDTH / 2, 214, lead, 2, col(EPASS_COL_SUBTEXT));
        snprintf(hint, sizeof(hint), "PUT ROMS IN /SD/ROMS/%s",
                 system ? system->folder : "");
        for (char *p = hint; *p; ++p) {
            if (*p >= 'a' && *p <= 'z')
                *p = (char)(*p - 'a' + 'A');
        }
        ui_text_center(fb, UI_WIDTH / 2, 250, hint, 1, col(EPASS_COL_MUTED));
        ui_text_center(fb, UI_WIDTH / 2, 292, "LEGAL ROM FILES ONLY", 1,
                       col(EPASS_COL_MUTED));
    } else {
        size_t first = scroll;
        if (first >= count)
            first = count - 1;
        for (size_t row = 0; row < UI_ROM_VISIBLE_ROWS; ++row) {
            size_t index = first + row;
            if (index >= count)
                break;
            bool active = index == selected;
            int y = 52 + (int)row * 44;
            ui_gfx_round_rect(fb, 12, y, 336, 40, 9,
                              col(active ? EPASS_COL_TILE_FOCUS : EPASS_COL_ROW),
                              col(active ? EPASS_COL_ACCENT : EPASS_COL_DIVIDER),
                              active ? 2 : 1);
            char name[32];
            ui_text_fit(name, sizeof(name), files->names[index], 25);
            game_draw_text(fb, 24, y + 13, name, 2,
                           col(active ? EPASS_COL_TEXT : EPASS_COL_SUBTEXT));
        }
        if (first > 0)
            game_draw_text(fb, 174, 46, "^", 1, col(EPASS_COL_ACCENT));
        if (first + UI_ROM_VISIBLE_ROWS < count)
            game_draw_text(fb, 174, 574, "v", 1, col(EPASS_COL_ACCENT));
    }

    footer_two_lines(fb, "1 PREV  2 NEXT", "3 LOAD  4 BACK");
}

static void dpad_button(game_framebuffer_t *fb, const emu_pad_t *pad,
                        emu_button_t button, int x, int y, int size,
                        const char *arrow)
{
    if (!(pad->present_mask & EMU_BUTTON_BIT(button)))
        return;
    bool focused = pad->focus == button;
    bool pressed = focused && pad->pressing;
    uint32_t fill = pressed ? col(EPASS_COL_ACCENT)
                            : (focused ? col(EPASS_COL_BTN_FOCUS)
                                       : col(EPASS_COL_BTN));
    uint32_t border = pressed ? col(EPASS_COL_TEXT)
                              : (focused ? col(EPASS_COL_ACCENT)
                                         : col(EPASS_COL_CARD_BORDER));
    uint32_t fg = pressed ? col(EPASS_COL_HEADER)
                          : (focused ? col(EPASS_COL_TEXT)
                                     : col(EPASS_COL_SUBTEXT));
    ui_gfx_round_rect(fb, x, y, size, size, size / 5, fill, border,
                      focused || pressed ? 3 : 1);
    int tx = x + (size - ui_text_width(arrow, 3)) / 2;
    int ty = y + (size - 21) / 2;
    game_draw_text(fb, tx, ty, arrow, 3, fg);
}

static void round_button(game_framebuffer_t *fb, const emu_pad_t *pad,
                         emu_button_t button, int cx, int cy, int radius,
                         const char *label, int scale)
{
    if (!(pad->present_mask & EMU_BUTTON_BIT(button)))
        return;
    bool focused = pad->focus == button;
    bool pressed = focused && pad->pressing;
    uint32_t fill = pressed ? col(EPASS_COL_ACCENT)
                            : (focused ? col(EPASS_COL_BTN_FOCUS)
                                       : col(EPASS_COL_BTN));
    uint32_t border = pressed ? col(EPASS_COL_TEXT)
                              : (focused ? col(EPASS_COL_ACCENT)
                                         : col(EPASS_COL_CARD_BORDER));
    uint32_t fg = pressed ? col(EPASS_COL_HEADER) : col(EPASS_COL_TEXT);
    ui_gfx_circle(fb, cx, cy, radius, fill, border,
                  focused || pressed ? 3 : 2);
    int w = ui_text_width(label, scale);
    int h = 7 * scale;
    game_draw_text(fb, cx - w / 2, cy - h / 2, label, scale, fg);
}

static void pill_button(game_framebuffer_t *fb, const emu_pad_t *pad,
                        emu_button_t button, int cx, int y, int w, int h,
                        const char *label, int scale)
{
    if (!(pad->present_mask & EMU_BUTTON_BIT(button)))
        return;
    bool focused = pad->focus == button;
    bool pressed = focused && pad->pressing;
    uint32_t fill = pressed ? col(EPASS_COL_ACCENT)
                            : (focused ? col(EPASS_COL_BTN_FOCUS)
                                       : col(EPASS_COL_BTN));
    uint32_t border = pressed ? col(EPASS_COL_TEXT)
                              : (focused ? col(EPASS_COL_ACCENT)
                                         : col(EPASS_COL_CARD_BORDER));
    uint32_t fg = pressed ? col(EPASS_COL_HEADER) : col(EPASS_COL_TEXT);
    ui_gfx_round_rect(fb, cx - w / 2, y, w, h, h / 2, fill, border,
                      focused || pressed ? 3 : 1);
    int tw = ui_text_width(label, scale);
    game_draw_text(fb, cx - tw / 2, y + (h - 7 * scale) / 2, label, scale, fg);
}

void ui_draw_play_chrome(game_framebuffer_t *fb, const emu_system_t *system,
                         const emu_pad_t *pad)
{
    game_draw_fill(fb, col(EPASS_COL_BG_LIST));

    ui_gfx_fill(fb, 0, 0, UI_WIDTH, 30, col(EPASS_COL_HEADER));
    game_draw_text(fb, 12, 8, system->name, 2, col(EPASS_COL_TEXT));

    /* Outer border + recessed game box. ui_draw_game_pixels overlays inside it. */
    ui_gfx_fill(fb, UI_GAME_X - 2, UI_GAME_Y - 2, UI_GAME_W + 4,
                UI_GAME_H + 4, col(EPASS_COL_CARD_BORDER));
    ui_gfx_fill(fb, UI_GAME_X, UI_GAME_Y, UI_GAME_W, UI_GAME_H,
                0xff081018u);

    const char *label = emu_button_label(pad->focus);
    char status[32];
    snprintf(status, sizeof(status), "%s: %s",
             pad->pressing ? "PRESS" : "FOCUS", label);
    ui_text_center(fb, UI_WIDTH / 2, 326, status, 2,
                   col(pad->pressing ? EPASS_COL_WARN : EPASS_COL_ACCENT));
    ui_text_center(fb, UI_WIDTH / 2, 347, "1 PREV  2 NEXT", 2,
                   col(EPASS_COL_SUBTEXT));
    ui_text_center(fb, UI_WIDTH / 2, 365, "HOLD 3 PRESS   4 MENU", 2,
                   col(EPASS_COL_SUBTEXT));

    bool has_shoulders =
        (pad->present_mask &
         (EMU_BUTTON_BIT(EMU_BUTTON_L) | EMU_BUTTON_BIT(EMU_BUTTON_R))) != 0;
    if (!has_shoulders) {
        /* First-round 8-button layout (GB/GBC, NES). */
        dpad_button(fb, pad, EMU_BUTTON_UP, 74, 392, 44, "^");
        dpad_button(fb, pad, EMU_BUTTON_LEFT, 24, 440, 44, "<");
        ui_gfx_round_rect(fb, 74, 440, 44, 44, 8, col(0x242a31),
                          col(0x2b323a), 1);
        ui_gfx_circle(fb, 96, 462, 5, col(EPASS_COL_CARD_BORDER), 0, 0);
        dpad_button(fb, pad, EMU_BUTTON_RIGHT, 124, 440, 44, ">");
        dpad_button(fb, pad, EMU_BUTTON_DOWN, 74, 488, 44, "v");
        round_button(fb, pad, EMU_BUTTON_B, 231, 486, 34, "B", 4);
        round_button(fb, pad, EMU_BUTTON_A, 299, 438, 34, "A", 4);
        pill_button(fb, pad, EMU_BUTTON_SELECT, 110, 570, 116, 42, "SELECT", 2);
        pill_button(fb, pad, EMU_BUTTON_START, 250, 570, 116, 42, "START", 2);
    } else {
        /* GBA superset layout: two shoulder pills plus the same 8 keys,
         * compacted so all ten fit above the footer. */
        pill_button(fb, pad, EMU_BUTTON_L, 68, 388, 88, 36, "L", 3);
        pill_button(fb, pad, EMU_BUTTON_R, 292, 388, 88, 36, "R", 3);

        dpad_button(fb, pad, EMU_BUTTON_UP, 60, 436, 36, "^");
        dpad_button(fb, pad, EMU_BUTTON_LEFT, 20, 476, 36, "<");
        ui_gfx_round_rect(fb, 60, 476, 36, 36, 7, col(0x242a31),
                          col(0x2b323a), 1);
        ui_gfx_circle(fb, 78, 494, 4, col(EPASS_COL_CARD_BORDER), 0, 0);
        dpad_button(fb, pad, EMU_BUTTON_RIGHT, 100, 476, 36, ">");
        dpad_button(fb, pad, EMU_BUTTON_DOWN, 60, 516, 36, "v");

        round_button(fb, pad, EMU_BUTTON_B, 222, 508, 30, "B", 4);
        round_button(fb, pad, EMU_BUTTON_A, 292, 466, 30, "A", 4);

        pill_button(fb, pad, EMU_BUTTON_SELECT, 110, 558, 104, 38, "SELECT", 2);
        pill_button(fb, pad, EMU_BUTTON_START, 250, 558, 104, 38, "START", 2);
    }

    ui_gfx_fill(fb, 0, 622, UI_WIDTH, UI_HEIGHT - 622,
                col(EPASS_COL_HEADER));
    ui_text_center(fb, UI_WIDTH / 2, 627, "PHYSICAL 3 = PRESS FOCUSED KEY", 1,
                   col(EPASS_COL_MUTED));
}

void ui_draw_game_pixels(game_framebuffer_t *fb, const uint16_t *pixels,
                         int width, int height, int stride)
{
    if (!fb || !pixels || width <= 0 || height <= 0 || stride < width ||
        fb->format != GAME_PIXEL_FORMAT_RGB565)
        return;
    int sx = UI_GAME_W / width;
    int sy = UI_GAME_H / height;
    int scale = sx < sy ? sx : sy;
    if (scale < 1)
        return;
    int dw = width * scale;
    int dh = height * scale;
    int ox = UI_GAME_X + (UI_GAME_W - dw) / 2;
    int oy = UI_GAME_Y + (UI_GAME_H - dh) / 2;

    for (int y = 0; y < height; ++y) {
        const uint16_t *src = pixels + (size_t)y * stride;
        for (int py = 0; py < scale; ++py) {
            int dy = oy + y * scale + py;
            if (dy < 0 || dy >= fb->height)
                continue;
            uint16_t *dst =
                (uint16_t *)((uint8_t *)fb->pixels + (size_t)dy * fb->pitch) +
                ox;
            if (scale == 1) {
                memcpy(dst, src, (size_t)width * sizeof(uint16_t));
            } else {
                for (int x = 0; x < width; ++x) {
                    uint16_t c = src[x];
                    for (int px = 0; px < scale; ++px)
                        dst[x * scale + px] = c;
                }
            }
        }
    }
}

void ui_draw_pause_menu(game_framebuffer_t *fb, unsigned selected)
{
    static const char *const labels[UI_MENU_COUNT] = {
        "CONTINUE", "RESTART", "EXIT TO ROM LIST", "EXIT EMULATOR",
    };
    const int px = 36, py = 150, pw = 288, ph = 336;
    ui_gfx_round_rect(fb, px, py, pw, ph, 16, col(EPASS_COL_CARD),
                      col(EPASS_COL_ACCENT), 2);
    ui_text_center(fb, UI_WIDTH / 2, py + 22, "PAUSED", 3,
                   col(EPASS_COL_TEXT));
    for (unsigned i = 0; i < UI_MENU_COUNT; ++i) {
        bool active = i == selected;
        int y = py + 76 + (int)i * 48;
        ui_gfx_round_rect(fb, 54, y, 252, 38, 10,
                          col(active ? EPASS_COL_BTN_FOCUS : EPASS_COL_BTN),
                          col(active ? EPASS_COL_ACCENT : EPASS_COL_CARD_BORDER),
                          active ? 2 : 1);
        ui_text_center(fb, UI_WIDTH / 2, y + 12, labels[i], 2,
                       col(active ? EPASS_COL_TEXT : EPASS_COL_SUBTEXT));
    }
    ui_text_center(fb, UI_WIDTH / 2, py + 292, "3 OK   4 BACK", 2,
                   col(EPASS_COL_SUBTEXT));
}

void ui_draw_error(game_framebuffer_t *fb, const char *message)
{
    game_draw_fill(fb, col(EPASS_COL_BG_LIST));
    ui_gfx_fill(fb, 0, 0, UI_WIDTH, 44, col(EPASS_COL_HEADER));
    ui_text_center(fb, UI_WIDTH / 2, 15, "LOAD FAILED", 2,
                   col(EPASS_COL_DANGER_TEXT));
    ui_gfx_round_rect(fb, 24, 120, 312, 360, 14, col(EPASS_COL_CARD),
                      col(EPASS_COL_BTN_DANGER), 2);
    ui_text_center(fb, UI_WIDTH / 2, 148, "ERROR", 3,
                   col(EPASS_COL_DANGER_TEXT));

    char clean[400];
    ui_text_fit(clean, sizeof(clean), message ? message : "Rom load failed",
                300);
    /* Character wrap is deliberate: core messages may be long or unspaced. */
    const size_t cols = 25;
    size_t len = strlen(clean);
    int line = 0;
    for (size_t off = 0; off < len && line < 10; ++off) {
        size_t span = len - off;
        if (span > cols)
            span = cols;
        if (off + span < len) {
            size_t br = span;
            while (br > 0 && clean[off + br] != ' ')
                --br;
            if (br > 0 && clean[off + br] == ' ')
                span = br;
        }
        char row[32];
        if (span >= sizeof(row))
            span = sizeof(row) - 1;
        memcpy(row, clean + off, span);
        row[span] = '\0';
        game_draw_text(fb, 42, 210 + line * 25, row, 2,
                       col(EPASS_COL_TEXT));
        off += span;
        if (off < len && clean[off] == ' ')
            ++off;
        --off; /* loop increment advances into the next chunk */
        ++line;
    }

    ui_gfx_fill(fb, 0, 584, UI_WIDTH, UI_HEIGHT - 584,
                col(EPASS_COL_HEADER));
    ui_text_center(fb, UI_WIDTH / 2, 596, "3 / 4 : BACK TO ROM LIST", 2,
                   col(EPASS_COL_SUBTEXT));
    ui_text_center(fb, UI_WIDTH / 2, 618, "NO SAVES ARE WRITTEN IN THIS BUILD", 1,
                   col(EPASS_COL_MUTED));
}
