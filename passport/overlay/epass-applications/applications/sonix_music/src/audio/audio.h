#ifndef PASSPORT_MUSIC_AUDIO_H
#define PASSPORT_MUSIC_AUDIO_H

#include <limits.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { MUSIC_RATE = 48000, MUSIC_CHANNELS = 2, MUSIC_PERIOD = 512, MUSIC_VIS_FRAMES = 1024, MUSIC_VIS_RING_FRAMES = 65536 };
#define MUSIC_NO_TRACK UINT_MAX

typedef enum {
    PLAY_MODE_NORMAL = 0,
    PLAY_MODE_REPEAT_ALL,
    PLAY_MODE_REPEAT_ONE,
    PLAY_MODE_SHUFFLE,
    PLAY_MODE_SHUFFLE_REPEAT,
    PLAY_MODE_COUNT
} play_mode_t;

typedef enum {
    MUSIC_LOADING, MUSIC_PLAYING, MUSIC_PAUSED, MUSIC_FINISHED,
    MUSIC_BAD_FILE, MUSIC_NO_CARD, MUSIC_PCM_ERROR, MUSIC_SWITCHING, MUSIC_AUDIO_BUSY,
} playback_state_t;

typedef struct {
    /* Optional PCM reservation between workers, consumed only after join. */
    bool keep_pcm;
    int focus_fd;
    atomic_bool vis_enabled;
    struct pcm *idle_pcm;
    unsigned idle_card, idle_rate, idle_bits, idle_period, idle_count;
    pthread_t worker;
    pthread_mutex_t queue_mu;
    bool queue_mu_ready;
    char **queue_paths;
    unsigned queue_count;
    unsigned *queue_order;
    unsigned *play_order;
    unsigned order_pos;
    unsigned priority_next;
    atomic_uint queue_version;
    unsigned rng_state;
    char active_path[1024];
    play_mode_t mode;
    unsigned pending_seek_ms;
    atomic_uint ab_start_plus_one, ab_end_ms; /* zero means not marked */

    atomic_bool stop, pause, reopen, stop_after_current;
    atomic_bool running;
    atomic_bool force_16bit, test_tone, rg_enabled;
    atomic_uint volume, elapsed, elapsed_ms, duration, sample_peak;
    atomic_uint segment_start_ms, segment_end_ms, source_duration_ms;
    atomic_uint requested_track, current_track, track_seq, pcm_bits, pcm_rate, ring_fill_pct;
    int16_t *vis_ring;
    atomic_uint vis_write_pos;
    atomic_uint vis_cur_rate;
    atomic_int vis_delay_ms;
    atomic_uint vis_auto_delay_ms;
    atomic_uint vis_base_delay_ms;
    atomic_uint vis_ui_comp_ms;
    atomic_int vis_calib_delta_ms;
    atomic_int play_mode;
    atomic_int state;
    atomic_int open24_rc, open16_rc, last_errno;
    atomic_uint writes_ok, writes_epipe, writes_err, partial_writes, recov_count, prestart_ok;
    atomic_uint decode_waits;
    atomic_uint decode_ms, decode_wait_ms;
    atomic_uint decode_blocks, decode_max_us, decode_wait_max_us;
    atomic_uint last_req_frames, last_ack_frames, frames_written;
    atomic_int sample_min, sample_max;
    atomic_uint nonzero_words;
    atomic_uint sample_words[4];
    char open24_err[96];
    char open16_err[96];
    bool active;
} music_audio_t;

typedef struct {
    unsigned long long frames;
    unsigned wall_ms;
    unsigned decode_ms;
    unsigned max_block_us;
    int error;
} music_decode_benchmark_t;

void music_audio_init(music_audio_t *audio, play_mode_t initial_mode);
void music_audio_destroy(music_audio_t *audio);
bool music_audio_play_queue(music_audio_t *audio, char *const *tracks, unsigned count,
                            unsigned index, unsigned seek_ms);
bool music_audio_play_queue_ex(music_audio_t *audio, char *const *tracks, unsigned count,
                               unsigned index, unsigned seek_ms, bool start_paused);
bool music_audio_copy_queue(music_audio_t *audio, char ***paths_out, unsigned *count_out,
                            unsigned *index_out);
bool music_audio_enqueue(music_audio_t *audio, const char *path, bool play_next);
bool music_audio_play_order_pos(music_audio_t *audio, unsigned position);
bool music_audio_select_path(music_audio_t *audio,const char *path);
bool music_audio_move_order_pos(music_audio_t *audio, unsigned position, int direction);
bool music_audio_remove_order_pos(music_audio_t *audio, unsigned position);
void music_audio_clear_queue(music_audio_t *audio);
typedef enum { AB_UNAVAILABLE, AB_MARKED, AB_SHORT, AB_LOOPING, AB_CANCELLED } ab_result_t;
void music_audio_clear_ab(music_audio_t *audio);
bool music_audio_set_ab(music_audio_t *audio, unsigned start, unsigned end, unsigned position, bool seek);
ab_result_t music_audio_mark_ab(music_audio_t *audio);
bool music_audio_seek(music_audio_t *audio, unsigned seek_ms);
bool music_audio_next(music_audio_t *audio);
bool music_audio_prev(music_audio_t *audio);
play_mode_t music_audio_cycle_mode(music_audio_t *audio);
void music_audio_set_mode(music_audio_t *audio, play_mode_t mode);
bool music_audio_current_path(music_audio_t *audio, char *out, size_t size);
bool music_audio_vis_copy(const music_audio_t *audio, int16_t *lr_out,
                          unsigned max_frames, unsigned *out_frames, unsigned *out_rate);
bool music_audio_reopen(music_audio_t *audio);
void music_audio_release_device(music_audio_t *audio);
void music_audio_stop(music_audio_t *audio);
int music_audio_probe(const char *path);
bool music_audio_benchmark(const char *path, unsigned max_seconds,
                           const atomic_bool *cancel, music_decode_benchmark_t *result);
int music_codec_card(void);

#endif
