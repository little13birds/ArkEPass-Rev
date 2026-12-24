#include "ui.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "epass_storage.h"
#include "epass_theme.h"
#include "ui_gfx.h"

static int failures;

#define CHECK(expr)                                                            \
    do {                                                                       \
        if (!(expr)) {                                                         \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr);    \
            ++failures;                                                        \
        }                                                                      \
    } while (0)

#define FB_PIXELS (UI_WIDTH * UI_HEIGHT)
static uint16_t buffer_a[FB_PIXELS];
static uint16_t buffer_b[FB_PIXELS];

static uint16_t *fb16(game_framebuffer_t *fb)
{
    return (uint16_t *)fb->pixels;
}

static game_framebuffer_t make_fb(uint16_t *pixels)
{
    game_framebuffer_t fb = {
        .pixels = (uint32_t *)pixels,
        .width = UI_WIDTH,
        .height = UI_HEIGHT,
        .pitch = UI_WIDTH * 2,
        .format = GAME_PIXEL_FORMAT_RGB565,
    };
    return fb;
}

static uint16_t rgb565(uint32_t rgb)
{
    return (uint16_t)(((rgb >> 8) & 0xf800u) | ((rgb >> 5) & 0x07e0u) |
                      ((rgb >> 3) & 0x001fu));
}

static unsigned distinct_colors(const uint16_t *pixels)
{
    uint16_t seen[64];
    unsigned n = 0;
    for (int i = 0; i < FB_PIXELS; ++i) {
        uint16_t c = pixels[i];
        bool found = false;
        for (unsigned j = 0; j < n; ++j)
            if (seen[j] == c) {
                found = true;
                break;
            }
        if (!found && n < sizeof(seen) / sizeof(seen[0]))
            seen[n++] = c;
    }
    return n;
}

static unsigned count_color_near(const uint16_t *pixels, uint16_t color,
                                 int cx, int cy, int radius)
{
    unsigned n = 0;
    for (int y = cy - radius; y <= cy + radius; ++y) {
        for (int x = cx - radius; x <= cx + radius; ++x) {
            if (x < 0 || y < 0 || x >= UI_WIDTH || y >= UI_HEIGHT)
                continue;
            if (pixels[y * UI_WIDTH + x] == color)
                ++n;
        }
    }
    return n;
}

static void snapshot(const char *name, const uint16_t *pixels)
{
    const char *dir = getenv("EMULATOR_SNAPSHOT_DIR");
    if (!dir || !*dir)
        return;
    char path[512];
    snprintf(path, sizeof(path), "%s/%s.ppm", dir, name);
    FILE *f = fopen(path, "wb");
    if (!f) {
        perror(path);
        return;
    }
    fprintf(f, "P6\n%d %d\n255\n", UI_WIDTH, UI_HEIGHT);
    for (int i = 0; i < FB_PIXELS; ++i) {
        uint16_t c = pixels[i];
        unsigned char rgb[3];
        rgb[0] = (unsigned char)(((c >> 11) & 0x1f) * 255 / 31);
        rgb[1] = (unsigned char)(((c >> 5) & 0x3f) * 255 / 63);
        rgb[2] = (unsigned char)((c & 0x1f) * 255 / 31);
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
}

static void test_text_helpers(void)
{
    char out[16];
    ui_text_fit(out, sizeof(out), "hello.gb", 25);
    CHECK(strcmp(out, "hello.gb") == 0);
    ui_text_fit(out, sizeof(out), "abcdefghij", 7);
    CHECK(strcmp(out, "abcd...") == 0);
    ui_text_fit(out, sizeof(out), "ab", 2);
    CHECK(strcmp(out, "ab") == 0);
    ui_text_fit(out, sizeof(out), "abc", 2);
    CHECK(strcmp(out, "..") == 0);
    ui_text_fit(out, sizeof(out), "a\nb\x80", 25);
    CHECK(strcmp(out, "a?b?") == 0);
    ui_text_fit(out, sizeof(out), "0123456789", 5);
    CHECK(strcmp(out, "01...") == 0);
    ui_text_fit(out, 4, "abcdef", 25); /* dst limit still wins */
    CHECK(strcmp(out, "...") == 0);
    ui_text_fit(out, sizeof(out), NULL, 5);
    CHECK(out[0] == '\0');
    CHECK(ui_text_width("AB", 2) == 22);
    CHECK(ui_text_width("", 2) == 0);
    CHECK(ui_text_width(NULL, 2) == 0);
}

static void test_lists(void)
{
    game_framebuffer_t fb = make_fb(buffer_a);
    memset(buffer_a, 0, sizeof(buffer_a));
    ui_draw_systems(&fb, 0);
    CHECK(distinct_colors(buffer_a) > 4);
    snapshot("systems-gb", buffer_a);

    memcpy(buffer_b, buffer_a, sizeof(buffer_a));
    ui_draw_systems(&fb, 1);
    CHECK(memcmp(buffer_a, buffer_b, sizeof(buffer_a)) != 0);
    CHECK(distinct_colors(buffer_a) > 4);
    snapshot("systems-nes", buffer_a);

    memcpy(buffer_b, buffer_a, sizeof(buffer_a));
    ui_draw_systems(&fb, EMU_SYSTEM_GBA);
    CHECK(memcmp(buffer_a, buffer_b, sizeof(buffer_a)) != 0);
    CHECK(distinct_colors(buffer_a) > 4);
    snapshot("systems-gba", buffer_a);

    const char *gb_names[] = {"alpha.gb", "beta-title-very-long-name.gbc",
                              "emoji-name-\xe4\xb8\xad.gb"};
    const char *nes_names[] = {"contra-ish.nes", "homebrew.nes"};
    epass_files_t files = {.names = (char **)gb_names, .count = 3};
    memset(buffer_a, 0, sizeof(buffer_a));
    ui_draw_roms(&fb, emu_system_get(EMU_SYSTEM_GB), &files, true, 0, 0, 0);
    CHECK(distinct_colors(buffer_a) > 4);
    snapshot("roms-gb-selected0", buffer_a);
    memcpy(buffer_b, buffer_a, sizeof(buffer_a));
    ui_draw_roms(&fb, emu_system_get(EMU_SYSTEM_GB), &files, true, 0, 1, 0);
    CHECK(memcmp(buffer_a, buffer_b, sizeof(buffer_a)) != 0);
    snapshot("roms-gb-selected1", buffer_a);

    epass_files_t nes_files = {.names = (char **)nes_names, .count = 2};
    ui_draw_roms(&fb, emu_system_get(EMU_SYSTEM_NES), &nes_files, true, 0, 0, 0);
    CHECK(distinct_colors(buffer_a) > 4);
    snapshot("roms-nes", buffer_a);

    memset(buffer_a, 0, sizeof(buffer_a));
    epass_files_t empty = {0};
    ui_draw_roms(&fb, emu_system_get(EMU_SYSTEM_NES), &empty, true, 0, 0, 0);
    CHECK(distinct_colors(buffer_a) > 2);
    snapshot("roms-empty", buffer_a);

    ui_draw_roms(&fb, emu_system_get(EMU_SYSTEM_GB), &empty, false, 13, 0, 0);
    unsigned danger = count_color_near(
        buffer_a, rgb565(EPASS_COL_DANGER_TEXT), UI_WIDTH / 2, 230, 180);
    (void)danger;
    CHECK(distinct_colors(buffer_a) > 2);
    snapshot("roms-unreadable", buffer_a);

    /* More files than visible rows: scrolled window changes the drawn rows. */
    static char names_storage[40][32];
    static char *many_names[40];
    for (int i = 0; i < 40; ++i) {
        snprintf(names_storage[i], sizeof(names_storage[i]), "rom-%02d.gb", i);
        many_names[i] = names_storage[i];
    }
    epass_files_t many = {.names = many_names, .count = 40};
    ui_draw_roms(&fb, emu_system_get(EMU_SYSTEM_GB), &many, true, 0, 0, 0);
    memcpy(buffer_b, buffer_a, sizeof(buffer_a));
    ui_draw_roms(&fb, emu_system_get(EMU_SYSTEM_GB), &many, true, 0, 20, 14);
    CHECK(memcmp(buffer_a, buffer_b, sizeof(buffer_a)) != 0);
    snapshot("roms-scrolled", buffer_a);
}

static void test_play_and_menu(void)
{
    game_framebuffer_t fb = make_fb(buffer_a);
    emu_pad_t pad;
    CHECK(emu_pad_init(&pad, EMU_BUTTONS_FIRST_ROUND));

    memset(buffer_a, 0, sizeof(buffer_a));
    ui_draw_play_chrome(&fb, emu_system_get(EMU_SYSTEM_GB), &pad);
    CHECK(distinct_colors(buffer_a) > 8);
    unsigned focus_near_a = count_color_near(
        buffer_a, rgb565(EPASS_COL_BTN_FOCUS), 299, 438, 38);
    CHECK(focus_near_a > 1000);
    snapshot("play-focus-a", buffer_a);

    uint16_t buttons = 0;
    bool back = false;
    emu_pad_update(&pad, false, false, true, false, &buttons, &back);
    CHECK(buttons == EMU_BUTTON_BIT(EMU_BUTTON_A));
    ui_draw_play_chrome(&fb, emu_system_get(EMU_SYSTEM_GB), &pad);
    unsigned pressed_near_a = count_color_near(
        buffer_a, rgb565(EPASS_COL_ACCENT), 299, 438, 38);
    CHECK(pressed_near_a > 1000);
    snapshot("play-pressed-a", buffer_a);
    emu_pad_update(&pad, false, false, false, false, &buttons, &back);

    emu_pad_update(&pad, false, true, false, false, &buttons, &back);
    CHECK(pad.focus == EMU_BUTTON_SELECT);
    ui_draw_play_chrome(&fb, emu_system_get(EMU_SYSTEM_NES), &pad);
    CHECK(distinct_colors(buffer_a) > 8);
    snapshot("play-nes-focus-select", buffer_a);

    /* GBA adds the L/R shoulder keys; the 10-key layout must fit the screen. */
    emu_pad_t gba_pad;
    const emu_system_t *gba = emu_system_get(EMU_SYSTEM_GBA);
    CHECK(gba && emu_pad_init(&gba_pad, gba->buttons));
    CHECK(gba_pad.focus == EMU_BUTTON_A);
    emu_pad_update(&gba_pad, false, true, false, false, &buttons, &back);
    CHECK(gba_pad.focus == EMU_BUTTON_L);
    emu_pad_update(&gba_pad, false, true, false, false, &buttons, &back);
    CHECK(gba_pad.focus == EMU_BUTTON_R);
    ui_draw_play_chrome(&fb, gba, &gba_pad);
    CHECK(distinct_colors(buffer_a) > 8);
    CHECK(count_color_near(buffer_a, rgb565(EPASS_COL_BTN_FOCUS), 292, 406, 44) > 400);
    snapshot("play-gba-focus-r", buffer_a);
    emu_pad_update(&gba_pad, false, false, true, false, &buttons, &back);
    CHECK(gba_pad.pressing && buttons == EMU_BUTTON_BIT(EMU_BUTTON_R));
    ui_draw_play_chrome(&fb, gba, &gba_pad);
    CHECK(count_color_near(buffer_a, rgb565(EPASS_COL_ACCENT), 292, 406, 44) > 400);
    snapshot("play-gba-pressed-r", buffer_a);
    emu_pad_update(&gba_pad, false, false, false, false, &buttons, &back);

    /* RGB565 160x144 source at 2x; verify replication and box origin. */
    static uint16_t source[160 * 144];
    for (int i = 0; i < 160 * 144; ++i)
        source[i] = (uint16_t)((i * 37) & 0xffff);
    memset(buffer_a, 0, sizeof(buffer_a));
    game_draw_fill(&fb, 0xff000000u);
    ui_draw_game_pixels(&fb, source, 160, 144, 160);
    uint16_t *p = fb16(&fb);
    CHECK(p[UI_GAME_Y * UI_WIDTH + UI_GAME_X] == source[0]);
    CHECK(p[UI_GAME_Y * UI_WIDTH + UI_GAME_X + 1] == source[0]);
    CHECK(p[(UI_GAME_Y + 1) * UI_WIDTH + UI_GAME_X] == source[0]);
    CHECK(p[(UI_GAME_Y + 1) * UI_WIDTH + UI_GAME_X + 1] == source[0]);
    CHECK(p[UI_GAME_Y * UI_WIDTH + UI_GAME_X + 2] == source[1]);
    CHECK(p[(UI_GAME_Y + 287) * UI_WIDTH + UI_GAME_X + 319] ==
          source[143 * 160 + 159]);

    /* NES 256x240 at 1x centered inside the same 320x288 box. */
    static uint16_t nes_source[256 * 240];
    for (int i = 0; i < 256 * 240; ++i)
        nes_source[i] = (uint16_t)(0x8000u | (i & 0x7fffu));
    game_draw_fill(&fb, 0xff000000u);
    ui_draw_game_pixels(&fb, nes_source, 256, 240, 256);
    CHECK(p[UI_GAME_Y * UI_WIDTH + UI_GAME_X] == 0); /* letterbox */
    int nx = UI_GAME_X + (UI_GAME_W - 256) / 2;
    int ny = UI_GAME_Y + (UI_GAME_H - 240) / 2;
    CHECK(p[ny * UI_WIDTH + nx] == nes_source[0]);
    CHECK(p[ny * UI_WIDTH + nx + 1] == nes_source[1]);
    CHECK(p[ny * UI_WIDTH + nx + 2] == nes_source[2]);
    CHECK(p[(ny + 239) * UI_WIDTH + nx + 255] == nes_source[239 * 256 + 255]);
    CHECK(p[(ny - 1) * UI_WIDTH + nx] == 0);

    /* Pause menu covers part of the frame and selection changes its pixels. */
    emu_pad_init(&pad, EMU_BUTTONS_FIRST_ROUND);
    ui_draw_play_chrome(&fb, emu_system_get(EMU_SYSTEM_GB), &pad);
    memcpy(buffer_b, buffer_a, sizeof(buffer_a));
    ui_draw_pause_menu(&fb, 0);
    CHECK(memcmp(buffer_a, buffer_b, sizeof(buffer_a)) != 0);
    snapshot("pause-continue", buffer_a);
    memcpy(buffer_b, buffer_a, sizeof(buffer_a));
    ui_draw_pause_menu(&fb, 2);
    CHECK(memcmp(buffer_a, buffer_b, sizeof(buffer_a)) != 0);
    snapshot("pause-exit-list", buffer_a);

    memset(buffer_a, 0, sizeof(buffer_a));
    ui_draw_error(&fb, "Cannot load gambatte_libretro.so: file missing from app directory. This message is deliberately long so it wraps across multiple lines and is clipped if needed.");
    CHECK(distinct_colors(buffer_a) > 4);
    snapshot("error", buffer_a);

    /* Other formats must be rejected by the play chrome cache precondition. */
    game_framebuffer_t argb = make_fb(buffer_a);
    argb.format = GAME_PIXEL_FORMAT_ARGB8888;
    memset(buffer_a, 0, sizeof(buffer_a));
    ui_draw_game_pixels(&argb, source, 160, 144, 160);
    CHECK(buffer_a[0] == 0);
}

int main(void)
{
    test_text_helpers();
    test_lists();
    test_play_and_menu();
    if (failures) {
        fprintf(stderr, "test_ui: %d failure(s)\n", failures);
        return EXIT_FAILURE;
    }
    printf("test_ui: PASS\n");
    return EXIT_SUCCESS;
}
