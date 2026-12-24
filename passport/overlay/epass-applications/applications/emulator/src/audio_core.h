#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The emulator process always produces this one hardware-native stream. */
#define EMU_AUDIO_RATE 48000u
#define EMU_AUDIO_CHANNELS 2u
#define EMU_AUDIO_PERIOD_FRAMES 512u
#define EMU_AUDIO_RING_FRAMES 16384u
#define EMU_AUDIO_RING_MASK (EMU_AUDIO_RING_FRAMES - 1u)

typedef struct {
    unsigned source_rate;
    bool bypass;
    bool have_prev;
    int16_t prev_l;
    int16_t prev_r;
    /* Q20 fraction between prev and the incoming frame; one integer is 1<<20. */
    uint32_t step_q20;
    uint32_t phase_q20;
} emu_audio_resampler_t;

/*
 * Pure, single-threaded part of the audio path. The device layer owns the
 * locking and supplies/consumes these functions. Keeping this file free of
 * TinyALSA/pthread allows host tests to check the exact integer conversions.
 */
typedef struct {
    int16_t ring[EMU_AUDIO_RING_FRAMES * EMU_AUDIO_CHANNELS];
    uint32_t head;
    uint32_t tail;
    uint64_t dropped_frames;
    emu_audio_resampler_t resampler;
} emu_audio_core_t;

void emu_audio_core_reset(emu_audio_core_t *core, unsigned source_rate);
void emu_audio_core_push(emu_audio_core_t *core, const int16_t *stereo,
                         size_t frames);
unsigned emu_audio_core_available(const emu_audio_core_t *core);
unsigned emu_audio_core_read(emu_audio_core_t *core, int16_t *stereo,
                             unsigned max_frames);
