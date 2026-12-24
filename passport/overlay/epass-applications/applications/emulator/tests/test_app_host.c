#define _POSIX_C_SOURCE 200809L

#include "app.h"

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "ui.h"

static int failures;

#define CHECK(expr)                                                            \
    do {                                                                       \
        if (!(expr)) {                                                         \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr);    \
            ++failures;                                                        \
        }                                                                      \
    } while (0)

static uint16_t fb_pixels[UI_WIDTH * UI_HEIGHT];

static game_framebuffer_t make_fb(void)
{
    game_framebuffer_t fb = {
        .pixels = (uint32_t *)fb_pixels,
        .width = UI_WIDTH,
        .height = UI_HEIGHT,
        .pitch = UI_WIDTH * 2,
        .format = GAME_PIXEL_FORMAT_RGB565,
    };
    return fb;
}

static unsigned distinct_colors(void)
{
    uint16_t seen[128];
    unsigned n = 0;
    for (int i = 0; i < UI_WIDTH * UI_HEIGHT; ++i) {
        uint16_t c = fb_pixels[i];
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

static void snapshot(const char *name)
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
    for (int i = 0; i < UI_WIDTH * UI_HEIGHT; ++i) {
        uint16_t c = fb_pixels[i];
        unsigned char rgb[3];
        rgb[0] = (unsigned char)(((c >> 11) & 0x1f) * 255 / 31);
        rgb[1] = (unsigned char)(((c >> 5) & 0x3f) * 255 / 63);
        rgb[2] = (unsigned char)((c & 0x1f) * 255 / 31);
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
}

static bool copy_file(const char *src, const char *dst)
{
    FILE *in = fopen(src, "rb");
    if (!in)
        return false;
    FILE *out = fopen(dst, "wb");
    if (!out) {
        fclose(in);
        return false;
    }
    char buf[4096];
    size_t n;
    bool ok = true;
    while ((n = fread(buf, 1, sizeof(buf), in)) > 0) {
        if (fwrite(buf, 1, n, out) != n) {
            ok = false;
            break;
        }
    }
    if (ferror(in))
        ok = false;
    if (fclose(out) != 0)
        ok = false;
    fclose(in);
    return ok;
}

static uint32_t core_frame_hash(emu_app_t *app)
{
    int w = 0, h = 0, stride = 0;
    const uint16_t *p = emu_core_frame(app->core, &w, &h, &stride);
    uint32_t hash = 2166136261u;
    for (int y = 0; y < h; ++y) {
        const uint16_t *row = p + (size_t)y * stride;
        for (int x = 0; x < w; ++x) {
            hash ^= row[x] & 0xffu;
            hash *= 16777619u;
            hash ^= row[x] >> 8;
            hash *= 16777619u;
        }
    }
    return hash;
}

static bool press_key(emu_app_t *app, bool prev, bool next, bool confirm,
                      bool key3_down, bool back)
{
    emu_app_input_t in = {
        .prev = prev,
        .next = next,
        .confirm_pressed = confirm,
        .confirm_down = key3_down,
        .back_pressed = back,
    };
    return emu_app_input(app, &in);
}

static void idle_input(emu_app_t *app)
{
    emu_app_input_t in = {0};
    emu_app_input(app, &in);
}

static void run_playing_frames(emu_app_t *app, int count)
{
    for (int i = 0; i < count; ++i) {
        idle_input(app);
        if (app->mode == EMU_APP_PLAYING)
            emu_app_run_frame(app);
    }
}

static void test_main_flow(const char *root, const char *core_dir)
{
    emu_app_t app;
    CHECK(emu_app_init(&app, root, core_dir));
    CHECK(app.mode == EMU_APP_SYSTEMS && app.running);
    game_framebuffer_t fb = make_fb();
    emu_app_render(&app, &fb);
    CHECK(distinct_colors() > 5);

    /* Select system 1 (NES), then back to GB. */
    press_key(&app, false, true, false, false, false);
    CHECK(app.system_index == EMU_SYSTEM_NES);
    press_key(&app, true, false, false, false, false);
    CHECK(app.system_index == EMU_SYSTEM_GB);

    /* Open GB ROM list and load its one fixture. */
    press_key(&app, false, false, true, true, false);
    CHECK(app.mode == EMU_APP_ROMS);
    CHECK(app.roms_opened && app.roms.files.count == 1);
    press_key(&app, false, false, true, true, false);
    CHECK(app.mode == EMU_APP_PLAYING);
    CHECK(app.core != NULL);
    CHECK(app.pad.focus == EMU_BUTTON_A);
    CHECK(!app.pad.pressing && app.pad.buttons == 0);
    idle_input(&app); /* KEY_3 release */
    CHECK(emu_app_run_frame(&app));
    run_playing_frames(&app, 360);
    CHECK(emu_core_run_count(app.core) == 361);
    int w = 0, h = 0, stride = 0;
    const uint16_t *frame = emu_core_frame(app.core, &w, &h, &stride);
    CHECK(frame && w == 160 && h == 144);
    emu_app_render(&app, &fb);
    CHECK(distinct_colors() > 10);
    snapshot("app-gb-playing");

    /* Physical 3 held on virtual A: only A is set, held for multiple frames. */
    uint32_t hash_before = core_frame_hash(&app);
    press_key(&app, false, false, true, true, false);
    CHECK(app.pad.pressing && app.pad.focus == EMU_BUTTON_A);
    CHECK(app.pad.buttons == EMU_BUTTON_BIT(EMU_BUTTON_A));
    /* While held, physical 1/2 are ignored and the focus does not move. */
    press_key(&app, true, true, false, true, false);
    CHECK(app.pad.focus == EMU_BUTTON_A && app.pad.buttons == EMU_BUTTON_BIT(EMU_BUTTON_A));
    for (int i = 0; i < 3; ++i)
        emu_app_run_frame(&app);
    CHECK(app.pad.buttons == EMU_BUTTON_BIT(EMU_BUTTON_A));
    idle_input(&app); /* KEY_3 released */
    CHECK(!app.pad.pressing && app.pad.buttons == 0);
    /* dmg-acid2 is input-independent; the core still ran, so only smoke-check. */
    (void)hash_before;

    /* Focus moves after release; choose SELECT, then open the menu via KEY_4. */
    press_key(&app, false, true, false, false, false);
    CHECK(app.pad.focus == EMU_BUTTON_SELECT);
    press_key(&app, false, false, true, true, false);
    CHECK(app.pad.pressing && app.pad.buttons == EMU_BUTTON_BIT(EMU_BUTTON_SELECT));
    uint64_t before_menu = emu_core_run_count(app.core);
    press_key(&app, false, false, false, true, true);
    CHECK(app.mode == EMU_APP_MENU);
    CHECK(app.pad.buttons == 0 && !app.pad.pressing);
    emu_app_render(&app, &fb);
    snapshot("app-gb-menu");
    /* No core frame may advance while paused. */
    for (int i = 0; i < 5; ++i) {
        idle_input(&app);
        CHECK(!emu_app_run_frame(&app));
    }
    CHECK(emu_core_run_count(app.core) == before_menu);

    /* 4 closes the menu and never causes a phantom held virtual button. */
    press_key(&app, false, false, false, true, true);
    CHECK(app.mode == EMU_APP_PLAYING);
    CHECK(app.pad.buttons == 0 && !app.pad.pressing);
    idle_input(&app); /* physical 3 release */
    CHECK(emu_app_run_frame(&app));
    CHECK(emu_core_run_count(app.core) == before_menu + 1);

    /* Reopen menu, select RESTART (index 1), confirm while KEY_3 still held. */
    press_key(&app, false, false, false, false, true);
    CHECK(app.mode == EMU_APP_MENU && app.menu_selected == UI_MENU_CONTINUE);
    press_key(&app, false, true, false, false, false);
    CHECK(app.menu_selected == UI_MENU_RESTART);
    press_key(&app, false, false, true, true, false);
    CHECK(app.mode == EMU_APP_PLAYING);
    CHECK(!app.pad.pressing && app.pad.buttons == 0);
    idle_input(&app);
    CHECK(emu_app_run_frame(&app));
    CHECK(!app.pad.pressing);

    /* Reopen, choose EXIT TO ROM LIST (index 2). */
    press_key(&app, false, false, false, false, true);
    press_key(&app, false, true, false, false, false);
    press_key(&app, false, true, false, false, false);
    CHECK(app.menu_selected == UI_MENU_EXIT_ROM_LIST);
    press_key(&app, false, false, true, true, false);
    CHECK(app.mode == EMU_APP_ROMS && app.core == NULL);
    idle_input(&app);

    /* Back to systems, choose NES, load it. */
    press_key(&app, false, false, false, false, true);
    CHECK(app.mode == EMU_APP_SYSTEMS);
    press_key(&app, false, true, false, false, false);
    CHECK(app.system_index == EMU_SYSTEM_NES);
    press_key(&app, false, false, true, true, false);
    CHECK(app.mode == EMU_APP_ROMS && app.roms_opened && app.roms.files.count == 1);
    press_key(&app, false, false, true, true, false);
    CHECK(app.mode == EMU_APP_PLAYING && app.core != NULL);
    idle_input(&app);
    run_playing_frames(&app, 10);
    frame = emu_core_frame(app.core, &w, &h, &stride);
    CHECK(frame && w >= 240 && w <= 256 && h >= 224 && h <= 240);
    emu_app_render(&app, &fb);
    CHECK(distinct_colors() > 10);
    snapshot("app-nes-playing");
    uint32_t idle_hash = core_frame_hash(&app);

    /* Hold physical 3 on virtual A: NES fixture switches to grayscale. */
    press_key(&app, false, false, true, true, false);
    CHECK(app.pad.pressing && app.pad.buttons == EMU_BUTTON_BIT(EMU_BUTTON_A));
    for (int i = 0; i < 3; ++i)
        emu_app_run_frame(&app);
    CHECK(core_frame_hash(&app) != idle_hash);
    emu_app_render(&app, &fb);
    snapshot("app-nes-pressed-a");
    press_key(&app, false, false, false, false, false); /* release */
    CHECK(!app.pad.pressing && app.pad.buttons == 0);
    run_playing_frames(&app, 3);
    CHECK(core_frame_hash(&app) == idle_hash);

    /* EXIT EMULATOR stops the app; cleanup must remain safe. */
    press_key(&app, false, false, false, false, true);
    press_key(&app, false, true, false, false, false);
    press_key(&app, false, true, false, false, false);
    press_key(&app, false, true, false, false, false);
    CHECK(app.menu_selected == UI_MENU_EXIT_APP);
    press_key(&app, false, false, true, true, false);
    CHECK(!app.running);
    emu_app_deinit(&app);
    /* All zero after deinit; close is idempotent at the app level. */
    CHECK(app.core == NULL);
}

static void test_error_and_empty_paths(const char *root, const char *core_dir)
{
    emu_app_t app;
    CHECK(emu_app_init(&app, root, core_dir));
    press_key(&app, false, false, true, true, false);
    CHECK(app.mode == EMU_APP_ROMS && app.roms_opened);
    CHECK(app.roms.files.count == 1);

    /* Missing core directory: selecting the ROM reaches the ERROR page. */
    emu_app_deinit(&app);
    CHECK(emu_app_init(&app, root, "/definitely/missing/emulator-cores"));
    press_key(&app, false, false, true, true, false);
    press_key(&app, false, false, true, true, false);
    CHECK(app.mode == EMU_APP_ERROR);
    CHECK(strstr(app.error, "Cannot load core") != NULL);
    CHECK(app.core == NULL);
    game_framebuffer_t fb = make_fb();
    emu_app_render(&app, &fb);
    CHECK(distinct_colors() > 4);
    snapshot("app-error-core");
    press_key(&app, false, false, true, true, false);
    CHECK(app.mode == EMU_APP_ROMS);
    emu_app_deinit(&app);

    /* Missing ROM root: list screen explains the failure; 4 backs out. */
    CHECK(emu_app_init(&app, "/definitely/missing/emulator-roms", core_dir));
    press_key(&app, false, false, true, true, false);
    CHECK(app.mode == EMU_APP_ROMS && !app.roms_opened && app.roms_error != 0);
    press_key(&app, false, false, false, false, true);
    CHECK(app.mode == EMU_APP_SYSTEMS);
    emu_app_deinit(&app);

    /* Root that exists with an empty gb dir: open succeeds with zero files. */
    char empty_root[512];
    snprintf(empty_root, sizeof(empty_root), "%s/empty", root);
    CHECK(mkdir(empty_root, 0700) == 0 || errno == EEXIST);
    char gbdir[600];
    snprintf(gbdir, sizeof(gbdir), "%s/gb", empty_root);
    CHECK(mkdir(gbdir, 0700) == 0 || errno == EEXIST);
    CHECK(emu_app_init(&app, empty_root, core_dir));
    press_key(&app, false, false, true, true, false);
    CHECK(app.mode == EMU_APP_ROMS && app.roms_opened && app.roms.files.count == 0);
    press_key(&app, false, true, false, false, false);
    press_key(&app, false, false, true, true, false); /* ignored on empty list */
    CHECK(app.mode == EMU_APP_ROMS);
    emu_app_render(&app, &fb);
    snapshot("app-roms-empty");
    emu_app_deinit(&app);
    rmdir(gbdir);
    rmdir(empty_root);
}


#ifdef EMULATOR_HAVE_GPSP
static void test_gba_flow(const char *root, const char *core_dir)
{
    emu_app_t app;
    CHECK(emu_app_init(&app, root, core_dir));
    CHECK(app.mode == EMU_APP_SYSTEMS && app.system_index == EMU_SYSTEM_GB);
    press_key(&app, false, true, false, false, false);
    press_key(&app, false, true, false, false, false);
    CHECK(app.system_index == EMU_SYSTEM_GBA);
    press_key(&app, false, false, true, true, false);
    CHECK(app.mode == EMU_APP_ROMS && app.roms_opened && app.roms.files.count == 1);
    press_key(&app, false, false, true, true, false);
    CHECK(app.mode == EMU_APP_PLAYING && app.core != NULL);
    CHECK(app.pad.present_mask == emu_system_get(EMU_SYSTEM_GBA)->buttons);
    CHECK(app.pad.focus == EMU_BUTTON_A && !app.pad.pressing);
    idle_input(&app);
    CHECK(emu_app_run_frame(&app));
    run_playing_frames(&app, 150);
    CHECK(emu_core_run_count(app.core) == 151);
    int w = 0, h = 0, stride = 0;
    const uint16_t *frame = emu_core_frame(app.core, &w, &h, &stride);
    CHECK(frame != NULL && w == 240 && h == 160);
    game_framebuffer_t fb = make_fb();
    emu_app_render(&app, &fb);
    CHECK(distinct_colors() > 8);
    snapshot("app-gba-playing");

    /* Focus cycle reaches the GBA-only shoulder buttons and holds R. */
    press_key(&app, false, true, false, false, false);
    CHECK(app.pad.focus == EMU_BUTTON_L);
    uint32_t before = core_frame_hash(&app);
    (void)before;
    press_key(&app, false, true, false, false, false);
    CHECK(app.pad.focus == EMU_BUTTON_R);
    press_key(&app, false, false, true, true, false);
    CHECK(app.pad.pressing && app.pad.buttons == EMU_BUTTON_BIT(EMU_BUTTON_R));
    for (int i = 0; i < 3; ++i)
        emu_app_run_frame(&app);
    emu_app_render(&app, &fb);
    snapshot("app-gba-pressed-r");
    press_key(&app, false, false, false, false, false);
    CHECK(!app.pad.pressing && app.pad.buttons == 0);
    run_playing_frames(&app, 2);
    CHECK(emu_core_run_count(app.core) == 156);
    emu_app_deinit(&app);
}
#endif

int main(void)
{
    char root[] = "/tmp/emulator-app-XXXXXX";
    if (!mkdtemp(root)) {
        perror("mkdtemp");
        return 2;
    }
    char gbdir[512], nesdir[512], dst[1024];
#ifdef EMULATOR_HAVE_GPSP
    char gbadir[512];
#endif
    snprintf(gbdir, sizeof(gbdir), "%s/gb", root);
    snprintf(nesdir, sizeof(nesdir), "%s/nes", root);
    CHECK(mkdir(gbdir, 0700) == 0);
    CHECK(mkdir(nesdir, 0700) == 0);
    snprintf(dst, sizeof(dst), "%s/dmg-acid2.gb", gbdir);
    CHECK(copy_file(EMULATOR_SOURCE_DIR "/tests/fixtures/dmg-acid2.gb", dst));
    snprintf(dst, sizeof(dst), "%s/minimal.nes", nesdir);
    CHECK(copy_file(EMULATOR_SOURCE_DIR "/tests/fixtures/minimal.nes", dst));
#ifdef EMULATOR_HAVE_GPSP
    snprintf(gbadir, sizeof(gbadir), "%s/gba", root);
    CHECK(mkdir(gbadir, 0700) == 0);
    snprintf(dst, sizeof(dst), "%s/hello.gba", gbadir);
    CHECK(copy_file(EMULATOR_SOURCE_DIR "/tests/fixtures/hello.gba", dst));
#endif

    const char *core_dir = getenv("EMULATOR_CORE_DIR");
    if (!core_dir || !*core_dir)
        core_dir = EMULATOR_CORE_DIR;

    test_main_flow(root, core_dir);
    test_error_and_empty_paths(root, core_dir);
#ifdef EMULATOR_HAVE_GPSP
    test_gba_flow(root, core_dir);
#endif

    char path[600];
    snprintf(path, sizeof(path), "%s/gb/dmg-acid2.gb", root); remove(path);
    snprintf(path, sizeof(path), "%s/nes/minimal.nes", root); remove(path);
#ifdef EMULATOR_HAVE_GPSP
    snprintf(path, sizeof(path), "%s/gba/hello.gba", root); remove(path);
    rmdir(gbadir);
#endif
    rmdir(gbdir); rmdir(nesdir); rmdir(root);

    if (failures) {
        fprintf(stderr, "test_app_host: %d failure(s)\n", failures);
        return EXIT_FAILURE;
    }
    printf("test_app_host: PASS\n");
    return EXIT_SUCCESS;
}
