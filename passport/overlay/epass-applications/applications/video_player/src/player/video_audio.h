#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <stdatomic.h>

typedef struct vp_audio vp_audio_t;

/* Only the standalone, single-player app opts in. Call after stopping the player. */
void vp_audio_set_session(bool enabled);
vp_audio_t *vp_audio_open(const char *path, atomic_int *paused, atomic_uint *volume);
/* Loop a standalone AAC file independently of any picture changes. */
vp_audio_t *vp_audio_open_loop(const char *path, atomic_int *paused, atomic_uint *volume);
void vp_audio_close(vp_audio_t *audio);
/* Reanchor from the pacer after seek or on the first frame of a loop. */
void vp_audio_anchor(vp_audio_t *audio, uint32_t video_ms);
void vp_audio_hold(vp_audio_t *audio);
bool vp_audio_clock(vp_audio_t *audio, uint32_t *ms);
