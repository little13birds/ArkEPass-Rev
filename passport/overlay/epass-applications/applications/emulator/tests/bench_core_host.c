#define _POSIX_C_SOURCE 200809L

/* Optional host-only throughput probe (not a target performance claim).
 * Build with EMULATOR_BUILD_TESTS=ON, then run from the build directory:
 *   ./emulator_bench_test [frames]
 * It prints host wall FPS and emulated-realtime multiples for both cores. */

#include "core.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static double now_sec(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

static int run_one(const char *label, emu_system_id_t system_id,
                   const char *core_path, const char *rom_path, int frames)
{
    const emu_system_t *sys = emu_system_get(system_id);
    char error[256] = {0};
    emu_core_t *core = emu_core_open(sys, core_path, rom_path, error,
                                     sizeof(error));
    if (!core) {
        fprintf(stderr, "%s: open failed: %s\n", label, error);
        return 1;
    }
    for (int i = 0; i < 30; ++i)
        emu_core_run(core, 0);
    double t0 = now_sec();
    for (int i = 0; i < frames; ++i)
        emu_core_run(core, (i & 63) == 0 ? EMU_BUTTON_BIT(EMU_BUTTON_A) : 0);
    double elapsed = now_sec() - t0;
    double host_fps = frames / elapsed;
    double native_fps = emu_core_fps(core);
    int w = 0, h = 0, stride = 0;
    emu_core_frame(core, &w, &h, &stride);
    printf("%s: frames=%d elapsed=%.3fs host=%.1ffps realtime=%.2fx "
           "frame=%dx%d audio_frames=%llu\n",
           label, frames, elapsed, host_fps,
           native_fps > 0.0 ? host_fps / native_fps : 0.0, w, h,
           (unsigned long long)emu_core_audio_frame_count(core));
    emu_core_close(core);
    return 0;
}

int main(int argc, char **argv)
{
    int frames = argc > 1 ? atoi(argv[1]) : 3000;
    if (frames <= 0)
        frames = 3000;
    int rc = run_one("Gambatte-GB", EMU_SYSTEM_GB, EMULATOR_GAMBATTE_CORE,
                     EMULATOR_SOURCE_DIR "/tests/fixtures/dmg-acid2.gb",
                     frames);
    rc |= run_one("QuickNES-NES", EMU_SYSTEM_NES, EMULATOR_QUICKNES_CORE,
                  EMULATOR_SOURCE_DIR "/tests/fixtures/minimal.nes", frames);
    return rc;
}
