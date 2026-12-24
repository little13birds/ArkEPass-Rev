#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "audio_core.h"

static int failures;
#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        ++failures; \
    } \
} while (0)

static void push_constant(emu_audio_core_t *core, unsigned frames, int16_t l,
                          int16_t r)
{
    int16_t in[256 * 2];
    for (unsigned i = 0; i < 256; ++i) {
        in[i * 2] = l;
        in[i * 2 + 1] = r;
    }
    while (frames) {
        unsigned part = frames < 256 ? frames : 256;
        emu_audio_core_push(core, in, part);
        frames -= part;
    }
}

static uint64_t expected_output(unsigned source_rate, unsigned input_frames)
{
    if (source_rate == EMU_AUDIO_RATE)
        return input_frames;
    if (input_frames < 2)
        return 0;
    /* Outputs n*source_rate < (input_frames-1)*48000. */
    uint64_t span = (uint64_t)(input_frames - 1) * EMU_AUDIO_RATE;
    return (span + source_rate - 1) / source_rate;
}

static void test_bypass(void)
{
    emu_audio_core_t *core = calloc(1, sizeof(*core));
    CHECK(core != NULL);
    if (!core)
        return;
    emu_audio_core_reset(core, EMU_AUDIO_RATE);
    CHECK(core->resampler.bypass);

    enum { N = 20000, CHUNK = 1000 };
    int16_t in[CHUNK * 2];
    int16_t out[EMU_AUDIO_RING_FRAMES * 2];
    unsigned total = 0;
    unsigned bad = 0;
    for (unsigned base = 0; base < N; base += CHUNK) {
        emu_audio_core_push(core, in, 0); /* no-op must be safe */
        for (unsigned i = 0; i < CHUNK; ++i) {
            in[i * 2] = (int16_t)((base + i) % 32000);
            in[i * 2 + 1] = (int16_t)(-(int)((base + i) % 31000));
        }
        emu_audio_core_push(core, in, CHUNK);
        unsigned got = emu_audio_core_read(core, out, EMU_AUDIO_RING_FRAMES);
        for (unsigned i = 0; i < got; ++i) {
            unsigned index = total + i;
            if (out[i * 2] != (int16_t)(index % 32000) ||
                out[i * 2 + 1] != (int16_t)(-(int)(index % 31000)))
                ++bad;
        }
        total += got;
    }
    CHECK(total == N && bad == 0);
    CHECK(core->dropped_frames == 0);

    /* Fill the ring, verify bounded drop, then wrap by freeing room. */
    emu_audio_core_reset(core, EMU_AUDIO_RATE);
    push_constant(core, EMU_AUDIO_RING_FRAMES + 17, 1111, -2222);
    CHECK(core->dropped_frames == 17);
    CHECK(emu_audio_core_available(core) == EMU_AUDIO_RING_FRAMES);
    unsigned got = emu_audio_core_read(core, out, EMU_AUDIO_RING_FRAMES);
    CHECK(got == EMU_AUDIO_RING_FRAMES);
    unsigned same = 0;
    for (unsigned i = 0; i < got; ++i)
        same += (out[i * 2] == 1111 && out[i * 2 + 1] == -2222);
    CHECK(same == got);
    push_constant(core, 3, 7, 8);
    got = emu_audio_core_read(core, out, EMU_AUDIO_RING_FRAMES);
    CHECK(got == 3 && out[0] == 7 && out[1] == 8 &&
          out[4] == 7 && out[5] == 8);

    /* Zero/invalid rate is treated as safe bypass. */
    emu_audio_core_reset(core, 0);
    CHECK(core->resampler.bypass);
    push_constant(core, 2, 123, 456);
    CHECK(emu_audio_core_read(core, out, 10) == 2);
    free(core);
}

static void test_fractional_rates(void)
{
    emu_audio_core_t *core = calloc(1, sizeof(*core));
    CHECK(core != NULL);
    if (!core)
        return;
    int16_t out[EMU_AUDIO_RING_FRAMES * 2];
    const unsigned rates[] = {32768, 65536, 44100};
    for (unsigned k = 0; k < sizeof(rates) / sizeof(rates[0]); ++k) {
        unsigned rate = rates[k];
        const unsigned n = 4096;
        emu_audio_core_reset(core, rate);
        CHECK(!core->resampler.bypass);
        push_constant(core, n, 1234, -2345);
        uint64_t expected = expected_output(rate, n);
        CHECK(emu_audio_core_available(core) == expected);
        unsigned got = emu_audio_core_read(core, out, EMU_AUDIO_RING_FRAMES);
        CHECK(got == expected);
        unsigned bad = 0;
        for (unsigned i = 0; i < got; ++i)
            bad += (out[i * 2] != 1234 || out[i * 2 + 1] != -2345);
        CHECK(bad == 0);
        CHECK(core->dropped_frames == 0);
        printf("audio: %u Hz -> 48000: %u input frames = %u output frames\n",
               rate, n, got);
    }

    /* 32768 -> 48000 exact linear interpolation: x0=0, x1=30000. */
    emu_audio_core_reset(core, 32768);
    const int16_t pair0[2] = {0, 0};
    const int16_t pair1[2] = {30000, -30000};
    emu_audio_core_push(core, pair0, 1);
    CHECK(emu_audio_core_available(core) == 0);
    emu_audio_core_push(core, pair1, 1);
    CHECK(emu_audio_core_available(core) == 2);
    CHECK(emu_audio_core_read(core, out, 8) == 2);
    CHECK(out[0] == 0 && out[1] == 0);
    /* Right shift is arithmetic on the target: positive 20479, negative -20480. */
    CHECK(out[2] == 20479 && out[3] == -20480);

    /* Reset drops pending output and restarts the one-sample prime. */
    emu_audio_core_reset(core, 32768);
    push_constant(core, 10, 5, 6);
    CHECK(emu_audio_core_available(core) > 0);
    emu_audio_core_reset(core, 32768);
    CHECK(emu_audio_core_available(core) == 0);
    emu_audio_core_push(core, pair0, 1);
    emu_audio_core_push(core, pair1, 1);
    CHECK(emu_audio_core_available(core) == 2);
    CHECK(emu_audio_core_read(core, out, 8) == 2);
    CHECK(out[2] == 20479);
    free(core);
}

int main(void)
{
    test_bypass();
    test_fractional_rates();
    if (failures) {
        fprintf(stderr, "test_audio_host: %d failure(s)\n", failures);
        return EXIT_FAILURE;
    }
    printf("test_audio_host: PASS\n");
    return EXIT_SUCCESS;
}
