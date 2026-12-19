#ifndef PASSPORT_MUSIC_AUDIO_H
#define PASSPORT_MUSIC_AUDIO_H

#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <limits.h>

enum { MUSIC_RATE = 48000, MUSIC_CHANNELS = 2, MUSIC_PERIOD = 512 };
#define MUSIC_NO_TRACK UINT_MAX

typedef enum {
    MUSIC_LOADING, MUSIC_PLAYING, MUSIC_PAUSED, MUSIC_FINISHED,
    MUSIC_BAD_FILE, MUSIC_NO_CARD, MUSIC_PCM_ERROR, MUSIC_SWITCHING,
} playback_state_t;

typedef struct {
    pthread_t worker;
    char *const *tracks;
    unsigned track_count;
    atomic_bool stop, pause, reopen;
    atomic_bool running;
    atomic_bool force_16bit, test_tone;
    atomic_uint volume, elapsed, elapsed_ms, duration, sample_peak;
    atomic_uint requested_track, current_track, pcm_bits;
    atomic_int state;
    atomic_int open24_rc, open16_rc, last_errno;
    atomic_uint writes_ok, writes_epipe, writes_err, partial_writes, recov_count, prestart_ok;
    atomic_uint last_req_frames, last_ack_frames, frames_written;
    atomic_int sample_min, sample_max;
    atomic_uint nonzero_words;
    atomic_uint sample_words[4];
    char open24_err[96];
    char open16_err[96];
    bool active;
} music_audio_t;

bool music_audio_play(music_audio_t *audio, char *const *tracks, unsigned count, unsigned index);
bool music_audio_reopen(music_audio_t *audio);
void music_audio_stop(music_audio_t *audio);
int music_audio_probe(const char *path);
int music_codec_card(void);

#endif
