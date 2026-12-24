#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct emu_audio emu_audio_t;

/*
 * Opens the one process-wide 48 kHz stereo S16 output session. Returns NULL
 * when the codec/focus is unavailable; the app stays silent in that case.
 * The returned object owns acquired focus, PCM and one writer thread.
 */
emu_audio_t *emu_audio_open(unsigned source_rate);
void emu_audio_close(emu_audio_t *audio);

/* Reset resampler/ring for a new core or a menu RESTART; PCM stays open. */
void emu_audio_set_source_rate(emu_audio_t *audio, unsigned source_rate);

/* Paused sessions keep writing silence to preserve the hardware clock. */
void emu_audio_set_paused(emu_audio_t *audio, bool paused);

/* Called from the libretro audio callbacks; never blocks on the device. */
void emu_audio_push(emu_audio_t *audio, const int16_t *stereo, size_t frames);
