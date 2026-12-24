#include "core.h"

#include <libretro.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;

#define CHECK(expr)                                                            \
    do {                                                                       \
        if (!(expr)) {                                                         \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr);    \
            ++failures;                                                        \
        }                                                                      \
    } while (0)

typedef struct {
    uint64_t frames;
    uint64_t nonzero;
} audio_capture_t;

static void capture_audio(void *userdata, const int16_t *stereo, size_t frames)
{
    audio_capture_t *capture = userdata;
    capture->frames += frames;
    for (size_t i = 0; i < frames * 2u; ++i) {
        if (stereo[i])
            capture->nonzero++;
    }
}

static const char *env_or(const char *key, const char *fallback)
{
    const char *v = getenv(key);
    return v && *v ? v : fallback;
}

static void path_or(const char *env_key, const char *fallback_rel, char *out,
                    size_t out_size)
{
    const char *v = getenv(env_key);
    if (v && *v) {
        snprintf(out, out_size, "%s", v);
        return;
    }
    snprintf(out, out_size, "%s/%s", EMULATOR_SOURCE_DIR, fallback_rel);
}

static unsigned distinct_colors(const uint16_t *pixels, int width, int height,
                                int stride)
{
    uint16_t seen[64];
    unsigned n = 0;
    for (int y = 0; y < height; ++y) {
        const uint16_t *row = pixels + (size_t)y * stride;
        for (int x = 0; x < width; ++x) {
            uint16_t c = row[x];
            bool found = false;
            for (unsigned j = 0; j < n; ++j)
                if (seen[j] == c) {
                    found = true;
                    break;
                }
            if (!found && n < sizeof(seen) / sizeof(seen[0]))
                seen[n++] = c;
        }
    }
    return n;
}

static uint32_t frame_hash(const uint16_t *pixels, int width, int height,
                           int stride)
{
    uint32_t hash = 2166136261u;
    for (int y = 0; y < height; ++y) {
        const uint16_t *row = pixels + (size_t)y * stride;
        for (int x = 0; x < width; ++x) {
            hash ^= row[x] & 0xffu;
            hash *= 16777619u;
            hash ^= row[x] >> 8;
            hash *= 16777619u;
        }
    }
    return hash;
}

static void dump_frame(const char *label, const uint16_t *pixels, int width,
                       int height, int stride)
{
    const char *dir = getenv("EMULATOR_FRAME_DUMP_DIR");
    if (!dir || !*dir || !pixels || width <= 0 || height <= 0)
        return;
    char path[512];
    snprintf(path, sizeof(path), "%s/%s.ppm", dir, label);
    FILE *f = fopen(path, "wb");
    if (!f) {
        perror(path);
        return;
    }
    fprintf(f, "P6\n%d %d\n255\n", width, height);
    for (int y = 0; y < height; ++y) {
        const uint16_t *row = pixels + (size_t)y * stride;
        for (int x = 0; x < width; ++x) {
            uint16_t c = row[x];
            unsigned char rgb[3];
            rgb[0] = (unsigned char)(((c >> 11) & 0x1f) * 255 / 31);
            rgb[1] = (unsigned char)(((c >> 5) & 0x3f) * 255 / 63);
            rgb[2] = (unsigned char)((c & 0x1f) * 255 / 31);
            fwrite(rgb, 1, 3, f);
        }
    }
    fclose(f);
}

static void test_error_paths(const char *gb_core, const char *gb_rom)
{
    char error[256];
    const emu_system_t *gb = emu_system_get(EMU_SYSTEM_GB);
    CHECK(!emu_core_open(NULL, gb_core, gb_rom, error, sizeof(error)));
    CHECK(error[0] != '\0');
    CHECK(!emu_core_open(gb, "/definitely/not/a/core.so", gb_rom, error,
                         sizeof(error)));
    CHECK(strstr(error, "Cannot load core") != NULL);
    CHECK(!emu_core_open(gb, gb_core, "/definitely/not/a/rom.gb", error,
                         sizeof(error)));
    CHECK(strstr(error, "Cannot open ROM") != NULL);
    CHECK(emu_core_frame(NULL, NULL, NULL, NULL) == NULL);
    CHECK(emu_core_fps(NULL) == 0.0);
    emu_core_close(NULL);
    emu_core_run(NULL, 0);
    emu_core_reset(NULL);
}

static void test_gambatte(const char *core_path, const char *rom_path)
{
    char error[256] = {0};
    const emu_system_t *gb = emu_system_get(EMU_SYSTEM_GB);
    emu_core_t *core = emu_core_open(gb, core_path, rom_path, error,
                                     sizeof(error));
    if (!core) {
        fprintf(stderr, "gambatte open failed: %s\n", error);
        ++failures;
        return;
    }
    CHECK(error[0] == '\0');
    double fps = emu_core_fps(core);
    printf("gambatte: fps=%.5f\n", fps);
    CHECK(fps > 59.0 && fps < 60.5);
    double audio_rate = emu_core_audio_rate(core);
    printf("gambatte: audio_rate=%.0f\n", audio_rate);
    CHECK(audio_rate > 32000.0 && audio_rate < 33500.0);
    audio_capture_t capture = {0};
    emu_core_set_audio_sink(core, capture_audio, &capture);
    CHECK(emu_core_video_format(core) == RETRO_PIXEL_FORMAT_RGB565);

    int w = -1, h = -1, stride = 0;
    CHECK(emu_core_frame(core, &w, &h, &stride) != NULL);
    CHECK(w == 0 && h == 0 && stride >= 160);

    CHECK(emu_core_map_buttons(core, EMU_BUTTON_BIT(EMU_BUTTON_UP)) ==
          (1u << RETRO_DEVICE_ID_JOYPAD_UP));
    CHECK(emu_core_map_buttons(core, EMU_BUTTON_BIT(EMU_BUTTON_RIGHT)) ==
          (1u << RETRO_DEVICE_ID_JOYPAD_RIGHT));
    CHECK(emu_core_map_buttons(core, EMU_BUTTON_BIT(EMU_BUTTON_DOWN)) ==
          (1u << RETRO_DEVICE_ID_JOYPAD_DOWN));
    CHECK(emu_core_map_buttons(core, EMU_BUTTON_BIT(EMU_BUTTON_LEFT)) ==
          (1u << RETRO_DEVICE_ID_JOYPAD_LEFT));
    CHECK(emu_core_map_buttons(core, EMU_BUTTON_BIT(EMU_BUTTON_B)) ==
          (1u << RETRO_DEVICE_ID_JOYPAD_B));
    CHECK(emu_core_map_buttons(core, EMU_BUTTON_BIT(EMU_BUTTON_A)) ==
          (1u << RETRO_DEVICE_ID_JOYPAD_A));
    CHECK(emu_core_map_buttons(core, EMU_BUTTON_BIT(EMU_BUTTON_SELECT)) ==
          (1u << RETRO_DEVICE_ID_JOYPAD_SELECT));
    CHECK(emu_core_map_buttons(core, EMU_BUTTON_BIT(EMU_BUTTON_START)) ==
          (1u << RETRO_DEVICE_ID_JOYPAD_START));
    CHECK(emu_core_map_buttons(core, EMU_BUTTON_BIT(EMU_BUTTON_L)) == 0);
    CHECK(emu_core_map_buttons(core, EMU_BUTTON_BIT(EMU_BUTTON_R)) == 0);

    /* No second core instance may be active at once. */
    char second_error[256] = {0};
    CHECK(!emu_core_open(gb, core_path, rom_path, second_error,
                         sizeof(second_error)));
    CHECK(strstr(second_error, "already active") != NULL);

    for (int i = 0; i < 360; ++i) {
        emu_core_run(core, (i >= 300 && i < 330) ? EMU_BUTTON_BIT(EMU_BUTTON_A)
                                                 : 0);
    }
    const uint16_t *pixels = emu_core_frame(core, &w, &h, &stride);
    CHECK(pixels != NULL);
    CHECK(w == 160 && h == 144 && stride >= 160);
    CHECK(emu_core_run_count(core) == 360);
    CHECK(emu_core_audio_frame_count(core) > 0);
    unsigned colors = distinct_colors(pixels, w, h, stride);
    printf("gambatte: frame=%dx%d stride=%d colors=%u audio_frames=%llu\n", w,
           h, stride, colors,
           (unsigned long long)emu_core_audio_frame_count(core));
    CHECK(colors >= 4);
    CHECK(capture.frames == emu_core_audio_frame_count(core) &&
          capture.frames > 0);
    printf("gambatte: sink_frames=%llu nonzero=%llu\n",
           (unsigned long long)capture.frames,
           (unsigned long long)capture.nonzero);
    dump_frame("gambatte-acid2", pixels, w, h, stride);

    emu_core_reset(core);
    emu_core_run(core, 0);
    pixels = emu_core_frame(core, &w, &h, &stride);
    CHECK(pixels != NULL && w == 160 && h == 144);
    CHECK(emu_core_run_count(core) == 361);
    emu_core_close(core);
}

static void test_quicknes(const char *core_path, const char *rom_path)
{
    char error[256] = {0};
    const emu_system_t *nes = emu_system_get(EMU_SYSTEM_NES);
    emu_core_t *core = emu_core_open(nes, core_path, rom_path, error,
                                     sizeof(error));
    if (!core) {
        fprintf(stderr, "quicknes open failed: %s\n", error);
        ++failures;
        return;
    }
    CHECK(error[0] == '\0');
    double fps = emu_core_fps(core);
    printf("quicknes: fps=%.5f\n", fps);
    CHECK(fps > 59.0 && fps < 61.0);
    double audio_rate = emu_core_audio_rate(core);
    printf("quicknes: audio_rate=%.0f\n", audio_rate);
    CHECK(audio_rate == 48000.0);
    audio_capture_t capture = {0};
    emu_core_set_audio_sink(core, capture_audio, &capture);
    CHECK(emu_core_video_format(core) == RETRO_PIXEL_FORMAT_RGB565);

    CHECK(emu_core_map_buttons(core, EMU_BUTTON_BIT(EMU_BUTTON_A)) ==
          (1u << RETRO_DEVICE_ID_JOYPAD_A));
    CHECK(emu_core_map_buttons(core, EMU_BUTTON_BIT(EMU_BUTTON_B)) ==
          (1u << RETRO_DEVICE_ID_JOYPAD_B));
    CHECK(emu_core_map_buttons(core, EMU_BUTTON_BIT(EMU_BUTTON_UP)) ==
          (1u << RETRO_DEVICE_ID_JOYPAD_UP));
    CHECK(emu_core_map_buttons(core, EMU_BUTTON_BIT(EMU_BUTTON_START)) ==
          (1u << RETRO_DEVICE_ID_JOYPAD_START));
    CHECK(emu_core_map_buttons(core, EMU_BUTTON_BIT(EMU_BUTTON_SELECT)) ==
          (1u << RETRO_DEVICE_ID_JOYPAD_SELECT));
    CHECK(emu_core_map_buttons(core, EMU_BUTTON_BIT(EMU_BUTTON_L)) == 0);
    CHECK(emu_core_map_buttons(core, EMU_BUTTON_BIT(EMU_BUTTON_R)) == 0);

    for (int i = 0; i < 10; ++i)
        emu_core_run(core, 0);
    int w = 0, h = 0, stride = 0;
    const uint16_t *pixels = emu_core_frame(core, &w, &h, &stride);
    CHECK(pixels != NULL);
    printf("quicknes: frame=%dx%d stride=%d\n", w, h, stride);
    CHECK(w >= 240 && w <= 256 && h >= 224 && h <= 240 && stride >= w);
    CHECK(emu_core_run_count(core) == 10);
    CHECK(emu_core_audio_frame_count(core) > 0);
    unsigned colors = distinct_colors(pixels, w, h, stride);
    printf("quicknes: colors=%u audio_frames=%llu\n", colors,
           (unsigned long long)emu_core_audio_frame_count(core));
    CHECK(colors >= 4);
    uint32_t hash_idle = frame_hash(pixels, w, h, stride);
    dump_frame("quicknes-minimal", pixels, w, h, stride);
    emu_core_run(core, 0);
    CHECK(frame_hash(pixels, w, h, stride) == hash_idle);

    /* The fixture toggles PPUMASK grayscale when controller-1 A is held.
     * This proves that abstract virtual bits reach the actual 6502 joypad. */
    for (int i = 0; i < 3; ++i)
        emu_core_run(core, EMU_BUTTON_BIT(EMU_BUTTON_A));
    CHECK(frame_hash(pixels, w, h, stride) != hash_idle);
    unsigned colors_pressed = distinct_colors(pixels, w, h, stride);
    printf("quicknes: idle=0x%08x a_pressed=0x%08x colors_pressed=%u\n",
           hash_idle, frame_hash(pixels, w, h, stride), colors_pressed);
    CHECK(colors_pressed <= colors);
    for (int i = 0; i < 3; ++i)
        emu_core_run(core, 0);
    CHECK(frame_hash(pixels, w, h, stride) == hash_idle);
    CHECK(capture.frames == emu_core_audio_frame_count(core) &&
          capture.frames > 0);
    printf("quicknes: sink_frames=%llu nonzero=%llu\n",
           (unsigned long long)capture.frames,
           (unsigned long long)capture.nonzero);

    emu_core_reset(core);
    emu_core_run(core, 0);
    pixels = emu_core_frame(core, &w, &h, &stride);
    CHECK(pixels != NULL && w >= 240 && w <= 256);
    CHECK(emu_core_run_count(core) == 18);
    emu_core_close(core);
}


#ifdef EMULATOR_HAVE_GPSP
static void test_gpsp(const char *core_path, const char *rom_path)
{
    char error[256] = {0};
    const emu_system_t *gba = emu_system_get(EMU_SYSTEM_GBA);
    emu_core_t *core = emu_core_open(gba, core_path, rom_path, error,
                                     sizeof(error));
    if (!core) {
        fprintf(stderr, "gpsp open failed: %s\n", error);
        ++failures;
        return;
    }
    CHECK(error[0] == '\0');
    double fps = emu_core_fps(core);
    printf("gpsp: fps=%.5f\n", fps);
    CHECK(fps > 59.0 && fps < 61.0);
    double audio_rate = emu_core_audio_rate(core);
    printf("gpsp: audio_rate=%.0f\n", audio_rate);
    CHECK(audio_rate == 65536.0);
    audio_capture_t capture = {0};
    emu_core_set_audio_sink(core, capture_audio, &capture);
    CHECK(emu_core_video_format(core) == RETRO_PIXEL_FORMAT_RGB565);
    CHECK(emu_core_map_buttons(core, EMU_BUTTON_BIT(EMU_BUTTON_A)) ==
          (1u << RETRO_DEVICE_ID_JOYPAD_A));
    CHECK(emu_core_map_buttons(core, EMU_BUTTON_BIT(EMU_BUTTON_B)) ==
          (1u << RETRO_DEVICE_ID_JOYPAD_B));
    CHECK(emu_core_map_buttons(core, EMU_BUTTON_BIT(EMU_BUTTON_L)) ==
          (1u << RETRO_DEVICE_ID_JOYPAD_L));
    CHECK(emu_core_map_buttons(core, EMU_BUTTON_BIT(EMU_BUTTON_R)) ==
          (1u << RETRO_DEVICE_ID_JOYPAD_R));
    CHECK(emu_core_map_buttons(core, EMU_BUTTON_BIT(EMU_BUTTON_START)) ==
          (1u << RETRO_DEVICE_ID_JOYPAD_START));
    CHECK(emu_core_map_buttons(core, EMU_BUTTON_BIT(EMU_BUTTON_SELECT)) ==
          (1u << RETRO_DEVICE_ID_JOYPAD_SELECT));
    CHECK(emu_core_map_buttons(core, EMU_BUTTON_BIT(EMU_BUTTON_UP)) ==
          (1u << RETRO_DEVICE_ID_JOYPAD_UP));

    for (int i = 0; i < 180; ++i) {
        uint16_t bits = 0;
        if (i >= 120 && i < 130) bits |= EMU_BUTTON_BIT(EMU_BUTTON_A);
        if (i >= 130 && i < 140) bits |= EMU_BUTTON_BIT(EMU_BUTTON_B);
        if (i >= 140 && i < 150) bits |= EMU_BUTTON_BIT(EMU_BUTTON_L);
        if (i >= 150 && i < 160) bits |= EMU_BUTTON_BIT(EMU_BUTTON_R);
        if (i >= 160 && i < 170) bits |= EMU_BUTTON_BIT(EMU_BUTTON_START);
        emu_core_run(core, bits);
    }
    int w = 0, h = 0, stride = 0;
    const uint16_t *pixels = emu_core_frame(core, &w, &h, &stride);
    CHECK(pixels != NULL);
    printf("gpsp: frame=%dx%d stride=%d colors=%u audio_frames=%llu\n", w, h,
           stride, pixels ? distinct_colors(pixels, w, h, stride) : 0,
           (unsigned long long)emu_core_audio_frame_count(core));
    CHECK(w == 240 && h == 160 && stride >= 240);
    CHECK(emu_core_run_count(core) == 180);
    CHECK(emu_core_audio_frame_count(core) > 0);
    unsigned colors = pixels ? distinct_colors(pixels, w, h, stride) : 0;
    CHECK(colors >= 2);
    CHECK(capture.frames == emu_core_audio_frame_count(core) &&
          capture.frames > 0);
    printf("gpsp: sink_frames=%llu nonzero=%llu\n",
           (unsigned long long)capture.frames,
           (unsigned long long)capture.nonzero);
    if (pixels)
        dump_frame("gpsp-hello", pixels, w, h, stride);

    emu_core_reset(core);
    emu_core_run(core, 0);
    pixels = emu_core_frame(core, &w, &h, &stride);
    CHECK(pixels != NULL && w == 240 && h == 160);
    CHECK(emu_core_run_count(core) == 181);
    emu_core_close(core);
}
#endif

int main(void)
{
    char gb_core[700];
    char nes_core[700];
    char gb_rom[700];
    char nes_rom[700];
#ifdef EMULATOR_HAVE_GPSP
    char gba_core[700];
    char gba_rom[700];
#endif
    snprintf(gb_core, sizeof(gb_core), "%s", EMULATOR_GAMBATTE_CORE);
    snprintf(nes_core, sizeof(nes_core), "%s", EMULATOR_QUICKNES_CORE);
    path_or("EMULATOR_GB_ROM", "tests/fixtures/dmg-acid2.gb", gb_rom,
            sizeof(gb_rom));
    path_or("EMULATOR_NES_ROM", "tests/fixtures/minimal.nes", nes_rom,
            sizeof(nes_rom));
#ifdef EMULATOR_HAVE_GPSP
    snprintf(gba_core, sizeof(gba_core), "%s", EMULATOR_GPSP_CORE);
    path_or("EMULATOR_GBA_ROM", "tests/fixtures/hello.gba", gba_rom,
            sizeof(gba_rom));
    if (getenv("EMULATOR_GPSP_CORE"))
        snprintf(gba_core, sizeof(gba_core), "%s", env_or("EMULATOR_GPSP_CORE", gba_core));
#endif
    if (getenv("EMULATOR_GAMBATTE_CORE"))
        snprintf(gb_core, sizeof(gb_core), "%s",
                 env_or("EMULATOR_GAMBATTE_CORE", gb_core));
    if (getenv("EMULATOR_QUICKNES_CORE"))
        snprintf(nes_core, sizeof(nes_core), "%s",
                 env_or("EMULATOR_QUICKNES_CORE", nes_core));

    FILE *probe = fopen(gb_rom, "rb");
    if (!probe) {
        fprintf(stderr, "Missing GB fixture: %s\n", gb_rom);
        return EXIT_FAILURE;
    }
    fclose(probe);
    probe = fopen(nes_rom, "rb");
    if (!probe) {
        fprintf(stderr, "Missing NES fixture: %s\n", nes_rom);
        return EXIT_FAILURE;
    }
    fclose(probe);

    test_error_paths(gb_core, gb_rom);
    test_gambatte(gb_core, gb_rom);
    test_quicknes(nes_core, nes_rom);
#ifdef EMULATOR_HAVE_GPSP
    probe = fopen(gba_rom, "rb");
    if (!probe) {
        fprintf(stderr, "Missing GBA fixture: %s\n", gba_rom);
        return EXIT_FAILURE;
    }
    fclose(probe);
    test_gpsp(gba_core, gba_rom);
#endif

    if (failures) {
        fprintf(stderr, "test_core_host: %d failure(s)\n", failures);
        return EXIT_FAILURE;
    }
    printf("test_core_host: PASS\n");
    return EXIT_SUCCESS;
}
