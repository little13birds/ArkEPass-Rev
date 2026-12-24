#define _POSIX_C_SOURCE 200809L
#define _FILE_OFFSET_BITS 64
#include "audio.h"
#include "epass_audio_focus.h"
#include "epass_cue.h"
#include "aac_m4a.h"
#include "gain.h"
#include "duration.h"
#include "mp3_mad.h"
#include "ogg_opus.h"
#include "ogg_tremor.h"
#include "pcm_aiff.h"
#include "tags.h"

#include <errno.h>
#include <math.h>
#include <sched.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/ioctl.h>
#include <sys/resource.h>
#include <time.h>

#include <miniaudio.h>
#include <sound/asound.h>
#include <tinyalsa/asoundlib.h>

enum {
    MAX_PERIOD = 2048,       /* 10.67 ms @ 192 kHz (512 @ 48k, 1024 @ 96k, 2048 @ 192k) */
    FADE_FRAMES = 1024,
    PCM_PERIOD_COUNT = 32,   /* 341 ms ALSA capacity */
    PCM_PERIOD_MIN = 8,
    START_PERIODS = 4,
    EPIPE_PAD_PERIODS = 6,   /* 64 ms silence cushion after recovery */
    DECODE_RING_BLOCKS = 256,/* 2.73 s decoded PCM capacity */
    DECODE_LOW_WATER = 224,  /* Wake producer after ~341 ms consumption */
    PREFILL_BLOCKS = 64,     /* 683 ms decoded before playback starts */
    IO_BUF_BYTES = 65536,    /* 64 KB FILE* read buffer instead of musl 1 KB BUFSIZ */
    TONE_CYCLE = 48,
    EPIPE_WIN_MS = 2000,
    EPIPE_AVALANCHE_N = 4,
    MAX_OPEN_FAILS = 5,
};

typedef struct {
    struct pcm *pcm;
    unsigned card;
    unsigned bits;
    unsigned rate;
    unsigned period_frames;
    unsigned period_count;
    bool dma_started;
    bool need_reopen;
    uint32_t epipe_win_ms;
    unsigned epipe_win_count;
} playback_ctx_t;

typedef struct {
    int32_t samples[MAX_PERIOD * MUSIC_CHANNELS];
    unsigned frames;
} music_block_t;

typedef struct {
    FILE *file;
    char io_buf[IO_BUF_BYTES];
    ma_decoder decoder;
    bool use_mad;
    bool use_tremor;
    bool use_opus;
    bool use_aac;
    bool use_aiff;
    mp3_mad_t mad;
    ogg_tremor_t tremor;
    ogg_opus_t opus;
    aac_m4a_t aac;
    pcm_aiff_t aiff;
    unsigned src_rate;
    unsigned out_rate;
    uint32_t res_phase_q16;
    int32_t res_prev[2];
    int32_t res_cur[2];
    bool res_have_cur;
} decoder_stream_t;

typedef struct {
    pthread_mutex_t mu;
    pthread_cond_t can_read;
    pthread_cond_t can_write;
    music_block_t slots[DECODE_RING_BLOCKS];
    unsigned head, tail, count;
    bool done, decoded_ok, open_failed, abort;
    char *path;
    unsigned seek_ms;
    unsigned rate;
    unsigned period_frames;
    ma_uint64 start_frame, physical_frames, segment_start, segment_end;
    epass_cue_ref_t ref;
    epass_cue_t *cue;
    float rg_gain_db;
    float rg_peak;
    music_audio_t *audio;
    pthread_t thread;
    bool thread_active;
} decode_ring_t;

static bool is_native_rate(unsigned rate)
{
    return rate == 44100 || rate == 48000 || rate == 88200 ||
           rate == 96000 || rate == 176400 || rate == 192000;
}

static unsigned period_for_rate(unsigned rate)
{
    if (rate > 96000)
        return 2048;
    if (rate > 48000)
        return 1024;
    return MUSIC_PERIOD;
}

static uint32_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)((uint64_t)ts.tv_sec * 1000u + (uint64_t)(ts.tv_nsec / 1000000u));
}

static uint64_t now_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}

static void atomic_max_u32(atomic_uint *value, unsigned candidate)
{
    unsigned old = atomic_load_explicit(value, memory_order_relaxed);
    while (candidate > old &&
           !atomic_compare_exchange_weak_explicit(value, &old, candidate,
                                                   memory_order_relaxed, memory_order_relaxed)) {}
}

static void sleep_ms(unsigned ms)
{
    struct timespec ts = {.tv_sec = ms / 1000u, .tv_nsec = (long)(ms % 1000u) * 1000000L};
    while (nanosleep(&ts, &ts) < 0 && errno == EINTR) {
    }
}

static struct timespec mono_deadline_ms(unsigned ms)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    uint64_t ns = (uint64_t)ts.tv_nsec + (uint64_t)ms * 1000000ULL;
    ts.tv_sec += (time_t)(ns / 1000000000ULL);
    ts.tv_nsec = (long)(ns % 1000000000ULL);
    return ts;
}

static bool is_shuffle_mode(play_mode_t mode)
{
    return mode == PLAY_MODE_SHUFFLE || mode == PLAY_MODE_SHUFFLE_REPEAT;
}

static uint32_t xorshift32(unsigned *state)
{
    uint32_t x = *state ? *state : 0x6d2b79f5u;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *state = x;
    return x;
}

static void rebuild_order_locked(music_audio_t *audio, unsigned anchor, bool avoid_first)
{
    if (!audio->play_order || audio->queue_count == 0)
        return;
    for (unsigned i = 0; i < audio->queue_count; ++i)
        audio->play_order[i] = audio->queue_order ? audio->queue_order[i] : i;

    unsigned anchor_pos = 0;
    for (unsigned i = 0; i < audio->queue_count; ++i)
        if (audio->play_order[i] == anchor) {
            anchor_pos = i;
            break;
        }

    if (!is_shuffle_mode(audio->mode)) {
        audio->order_pos = anchor_pos;
        atomic_fetch_add(&audio->queue_version, 1);
        return;
    }

    if (audio->queue_count > 1) {
        if (!avoid_first && anchor < audio->queue_count) {
            unsigned displaced = audio->play_order[0];
            audio->play_order[0] = anchor;
            audio->play_order[anchor_pos] = displaced;
        }
        unsigned start = avoid_first ? 0u : 1u;
        for (unsigned i = audio->queue_count - 1; i > start; --i) {
            unsigned span = i - start + 1u;
            unsigned j = start + (unsigned)(xorshift32(&audio->rng_state) % span);
            unsigned tmp = audio->play_order[i];
            audio->play_order[i] = audio->play_order[j];
            audio->play_order[j] = tmp;
        }
        if (avoid_first && anchor < audio->queue_count && audio->play_order[0] == anchor) {
            unsigned swap_idx = 1u + (unsigned)(xorshift32(&audio->rng_state) % (audio->queue_count - 1u));
            unsigned tmp = audio->play_order[0];
            audio->play_order[0] = audio->play_order[swap_idx];
            audio->play_order[swap_idx] = tmp;
        }
    }
    audio->order_pos = 0;
    atomic_fetch_add(&audio->queue_version, 1);
}

static void free_queue_locked(music_audio_t *audio)
{
    for (unsigned i = 0; i < audio->queue_count; ++i)
        free(audio->queue_paths[i]);
    free(audio->queue_paths);
    free(audio->play_order);
    free(audio->queue_order);
    audio->queue_paths = NULL;
    audio->play_order = NULL;
    audio->queue_order = NULL;
    audio->queue_count = 0;
    audio->order_pos = 0;
    audio->priority_next = MUSIC_NO_TRACK;
}

static ma_result stream_on_read(ma_decoder *decoder, void *out, size_t bytes, size_t *bytes_read)
{
    decoder_stream_t *s = decoder->pUserData;
    size_t got = fread(out, 1, bytes, s->file);
    if (bytes_read)
        *bytes_read = got;
    if (got == 0)
        return ferror(s->file) ? MA_IO_ERROR : MA_AT_END;
    return MA_SUCCESS;
}

static ma_result stream_on_seek(ma_decoder *decoder, ma_int64 offset, ma_seek_origin origin)
{
    decoder_stream_t *s = decoder->pUserData;
    int whence = SEEK_SET;
    if (origin == ma_seek_origin_current)
        whence = SEEK_CUR;
    else if (origin == ma_seek_origin_end)
        whence = SEEK_END;
    return fseeko(s->file, (off_t)offset, whence) == 0 ? MA_SUCCESS : MA_IO_ERROR;
}

static ma_result open_decoder_stream(const char *path, decoder_stream_t *s,
                                       unsigned *out_rate, unsigned *out_period)
{
    memset(&s->decoder, 0, sizeof(s->decoder));
    s->use_mad = false;
    s->use_tremor = false;
    s->use_opus = false;
    s->use_aac = false;
    s->use_aiff = false;
    s->src_rate = 0;
    s->out_rate = 0;
    s->res_phase_q16 = 0;
    s->res_prev[0] = s->res_prev[1] = 0;
    s->res_cur[0] = s->res_cur[1] = 0;
    s->res_have_cur = false;
    s->file = fopen(path, "rb");
    if (!s->file)
        return MA_DOES_NOT_EXIST;
    setvbuf(s->file, s->io_buf, _IOFBF, sizeof(s->io_buf));

    const char *ext = strrchr(path, '.');
    if (ext && !strcasecmp(ext, ".mp3")) {
        unsigned r = 0;
        if (mp3_mad_open(&s->mad, s->file, &r)) {
            s->use_mad = true;
            s->src_rate = r;
            s->out_rate = is_native_rate(r) ? r : MUSIC_RATE;
            if (out_rate) *out_rate = s->out_rate;
            if (out_period) *out_period = period_for_rate(s->out_rate);
            return MA_SUCCESS;
        }
        fclose(s->file);
        s->file = NULL;
        return MA_INVALID_FILE;
    }
    if (ext && !strcasecmp(ext, ".ogg")) {
        unsigned r = 0;
        if (ogg_tremor_open(&s->tremor, s->file, &r)) {
            s->use_tremor = true;
            s->src_rate = r;
            s->out_rate = is_native_rate(r) ? r : MUSIC_RATE;
            if (out_rate) *out_rate = s->out_rate;
            if (out_period) *out_period = period_for_rate(s->out_rate);
            return MA_SUCCESS;
        }
        fclose(s->file);
        s->file = NULL;
        return MA_INVALID_FILE;
    }
    if (ext && !strcasecmp(ext, ".opus")) {
        unsigned r = 0;
        if (ogg_opus_open(&s->opus, s->file, &r)) {
            s->use_opus = true;
            s->src_rate = r;
            s->out_rate = is_native_rate(r) ? r : MUSIC_RATE;
            if (out_rate) *out_rate = s->out_rate;
            if (out_period) *out_period = period_for_rate(s->out_rate);
            return MA_SUCCESS;
        }
        fclose(s->file);
        s->file = NULL;
        return MA_INVALID_FILE;
    }
    if (ext && (!strcasecmp(ext, ".m4a") || !strcasecmp(ext, ".aac"))) {
        unsigned r = 0;
        if (aac_m4a_open(&s->aac, s->file, !strcasecmp(ext, ".m4a"), &r)) {
            s->use_aac = true;
            s->src_rate = r;
            s->out_rate = is_native_rate(r) ? r : MUSIC_RATE;
            if (out_rate) *out_rate = s->out_rate;
            if (out_period) *out_period = period_for_rate(s->out_rate);
            return MA_SUCCESS;
        }
        fclose(s->file);
        s->file = NULL;
        return MA_INVALID_FILE;
    }
    if (ext && (!strcasecmp(ext, ".aiff") || !strcasecmp(ext, ".aif"))) {
        unsigned r = 0;
        if (pcm_aiff_open(&s->aiff, s->file, &r)) {
            s->use_aiff = true;
            s->src_rate = r;
            s->out_rate = is_native_rate(r) ? r : MUSIC_RATE;
            if (out_rate) *out_rate = s->out_rate;
            if (out_period) *out_period = period_for_rate(s->out_rate);
            return MA_SUCCESS;
        }
        fclose(s->file);
        s->file = NULL;
        return MA_INVALID_FILE;
    }

    ma_result rc = ma_decoder_init(stream_on_read, stream_on_seek, s, NULL, &s->decoder);
    if (rc != MA_SUCCESS) {
        fclose(s->file);
        s->file = NULL;
        return rc;
    }

    unsigned native_rate = s->decoder.outputSampleRate;
    unsigned target_rate = is_native_rate(native_rate) ? native_rate : MUSIC_RATE;
    if (s->decoder.outputFormat != ma_format_s32 ||
        s->decoder.outputChannels != MUSIC_CHANNELS ||
        s->decoder.outputSampleRate != target_rate) {
        ma_decoder_uninit(&s->decoder);
        memset(&s->decoder, 0, sizeof(s->decoder));
        if (fseeko(s->file, 0, SEEK_SET) != 0) {
            fclose(s->file);
            s->file = NULL;
            return MA_IO_ERROR;
        }
        ma_decoder_config config = ma_decoder_config_init(ma_format_s32, MUSIC_CHANNELS, target_rate);
        rc = ma_decoder_init(stream_on_read, stream_on_seek, s, &config, &s->decoder);
        if (rc != MA_SUCCESS) {
            fclose(s->file);
            s->file = NULL;
            return rc;
        }
    }

    if (out_rate)
        *out_rate = target_rate;
    if (out_period)
        *out_period = period_for_rate(target_rate);
    return MA_SUCCESS;
}

static void close_decoder_stream(decoder_stream_t *s)
{
    if (s->use_mad) {
        mp3_mad_close(&s->mad);
        s->use_mad = false;
    } else if (s->use_tremor) {
        ogg_tremor_close(&s->tremor);
        s->use_tremor = false;
    } else if (s->use_opus) {
        ogg_opus_close(&s->opus);
        s->use_opus = false;
    } else if (s->use_aac) {
        aac_m4a_close(&s->aac);
        s->use_aac = false;
    } else if (s->use_aiff) {
        pcm_aiff_close(&s->aiff);
        s->use_aiff = false;
    } else {
        ma_decoder_uninit(&s->decoder);
    }
    if (s->file) {
        fclose(s->file);
        s->file = NULL;
    }
}

int music_codec_card(void)
{
    FILE *cards = fopen("/proc/asound/cards", "r");
    if (!cards)
        return -1;
    int card = -1;
    char row[256];
    while (fgets(row, sizeof(row), cards)) {
        if (strstr(row, "Passport-TAC5242") && sscanf(row, "%d [", &card) == 1)
            break;
        card = -1;
    }
    fclose(cards);
    return card;
}

static struct pcm *open_pcm_with_fallback(unsigned card, unsigned rate, unsigned period,
                                          enum pcm_format fmt, unsigned *period_count_out,
                                          const char **err_out)
{
    struct pcm *pcm = NULL;
    for (unsigned count = PCM_PERIOD_COUNT; count >= PCM_PERIOD_MIN; count /= 2) {
        unsigned start = START_PERIODS < count ? START_PERIODS : count / 2;
        struct pcm_config config = {
            .channels = MUSIC_CHANNELS, .rate = rate, .format = fmt,
            .period_size = period, .period_count = count,
            .start_threshold = period * start,
            .stop_threshold = period * count,
        };
        pcm = pcm_open(card, 0, PCM_OUT, &config);
        if (pcm && pcm_is_ready(pcm)) {
            if (period_count_out)
                *period_count_out = count;
            return pcm;
        }
        if (err_out)
            *err_out = pcm ? pcm_get_error(pcm) : "pcm_open NULL";
        if (pcm)
            pcm_close(pcm);
        pcm = NULL;
    }
    return NULL;
}

static struct pcm *open_playback(music_audio_t *audio, unsigned card,
                                 unsigned rate, unsigned period,
                                 unsigned *bits, unsigned *period_count_out)
{
    struct pcm *pcm = NULL;
    const char *err = "pcm_open NULL";
    audio->open24_err[0] = '\0';
    audio->open16_err[0] = '\0';
    atomic_store(&audio->open24_rc, 0);
    atomic_store(&audio->open16_rc, 0);

    if (!atomic_load(&audio->force_16bit)) {
        pcm = open_pcm_with_fallback(card, rate, period, PCM_FORMAT_S24_LE, period_count_out, &err);
        if (pcm) {
            atomic_store(&audio->open24_rc, 1);
            *bits = 24;
            return pcm;
        }
        atomic_store(&audio->open24_rc, -1);
        snprintf(audio->open24_err, sizeof(audio->open24_err), "%s", err);
    } else {
        snprintf(audio->open24_err, sizeof(audio->open24_err), "forced 16-bit");
    }

    err = "pcm_open NULL";
    pcm = open_pcm_with_fallback(card, rate, period, PCM_FORMAT_S16_LE, period_count_out, &err);
    if (pcm) {
        atomic_store(&audio->open16_rc, 1);
        *bits = 16;
        return pcm;
    }
    atomic_store(&audio->open16_rc, -1);
    snprintf(audio->open16_err, sizeof(audio->open16_err), "%s", err);
    fprintf(stderr, "sonix_music: %s\n", err);
    return NULL;
}

static unsigned frame_bytes(unsigned bits)
{
    return MUSIC_CHANNELS * (bits == 24 ? sizeof(int32_t) : sizeof(int16_t));
}

static void record_audio_block(music_audio_t *audio, const void *data, unsigned frames, unsigned bits)
{
    unsigned count = frames * MUSIC_CHANNELS;
    int32_t mn = INT32_MAX, mx = INT32_MIN;
    unsigned nz = 0;
    if (bits == 24) {
        const int32_t *w = data;
        for (unsigned i = 0; i < count; ++i) {
            int32_t v = w[i];
            if (v < mn) mn = v;
            if (v > mx) mx = v;
            if (v != 0) ++nz;
        }
        for (unsigned i = 0; i < 4; ++i)
            atomic_store(&audio->sample_words[i], i < count ? (uint32_t)w[i] : 0u);
    } else {
        const int16_t *h = data;
        for (unsigned i = 0; i < count; ++i) {
            int32_t v = h[i];
            if (v < mn) mn = v;
            if (v > mx) mx = v;
            if (v != 0) ++nz;
        }
        for (unsigned i = 0; i < 4; ++i)
            atomic_store(&audio->sample_words[i], i < count ? (uint32_t)(uint16_t)h[i] : 0u);
    }
    atomic_store(&audio->sample_min, count ? (int)mn : 0);
    atomic_store(&audio->sample_max, count ? (int)mx : 0);
    atomic_store(&audio->nonzero_words, nz);
}

static void note_epipe(music_audio_t *audio, playback_ctx_t *ctx)
{
    atomic_fetch_add(&audio->writes_epipe, 1);
    ctx->dma_started = false;
    uint32_t now = now_ms();
    if (ctx->epipe_win_count == 0 || (uint32_t)(now - ctx->epipe_win_ms) > EPIPE_WIN_MS) {
        ctx->epipe_win_ms = now;
        ctx->epipe_win_count = 1;
    } else if (++ctx->epipe_win_count >= EPIPE_AVALANCHE_N) {
        ctx->need_reopen = true;
    }
}

static int write_ioctl_once(music_audio_t *audio, int fd, const void *data, unsigned frames,
                            int *out_errno)
{
    for (;;) {
        struct snd_xferi transfer = {.buf = (void *)data, .frames = frames};
        atomic_store(&audio->last_req_frames, frames);
        int rc = ioctl(fd, SNDRV_PCM_IOCTL_WRITEI_FRAMES, &transfer);
        if (rc < 0 && errno == EINTR)
            continue;
        if (rc < 0) {
            *out_errno = errno;
            return -1;
        }
        if (transfer.result <= 0 || (unsigned long)transfer.result > frames) {
            *out_errno = -1;
            return -1;
        }
        *out_errno = 0;
        return (int)transfer.result;
    }
}

/* Fill silence frames in PREPARED state without triggering DMA on their own. */
static bool write_silence_raw(music_audio_t *audio, struct pcm *pcm, unsigned bits,
                              unsigned period_frames, unsigned periods, int *out_errno)
{
    static const int32_t silence[MAX_PERIOD * MUSIC_CHANNELS];
    int fd = pcm_get_file_descriptor(pcm);
    for (unsigned i = 0; i < periods; ++i) {
        const uint8_t *p = (const uint8_t *)silence;
        unsigned rem = period_frames;
        while (rem) {
            int done = write_ioctl_once(audio, fd, p, rem, out_errno);
            if (done <= 0)
                return false;
            atomic_store(&audio->last_ack_frames, (unsigned)done);
            atomic_fetch_add(&audio->writes_ok, 1);
            atomic_fetch_add(&audio->frames_written, (unsigned)done);
            rem -= (unsigned)done;
            p += frame_bytes(bits) * (unsigned)done;
        }
    }
    return true;
}

/* Bypass TinyALSA's cached pcm->prepared flag, which goes stale after direct ioctls. */
static int prepare_pcm(struct pcm *pcm)
{
    int rc;
    do {
        rc = ioctl(pcm_get_file_descriptor(pcm), SNDRV_PCM_IOCTL_PREPARE);
    } while (rc < 0 && errno == EINTR);
    return rc;
}

/* Only fail with MUSIC_PCM_ERROR if reopening the codec/PCM endpoint itself fails repeatedly. */
static bool recover_pcm(music_audio_t *audio, playback_ctx_t *ctx)
{
    unsigned rate = ctx->rate ? ctx->rate : MUSIC_RATE;
    unsigned period = ctx->period_frames ? ctx->period_frames : MUSIC_PERIOD;
    for (unsigned attempt = 0; attempt < MAX_OPEN_FAILS; ++attempt) {
        if (ctx->pcm) {
            pcm_close(ctx->pcm);
            ctx->pcm = NULL;
        }
        sleep_ms(20u * (attempt + 1u));
        if (atomic_load(&audio->stop))
            return false;

        unsigned bits = 0;
        unsigned pcnt = 0;
        ctx->pcm = open_playback(audio, ctx->card, rate, period, &bits, &pcnt);
        if (ctx->pcm && prepare_pcm(ctx->pcm) == 0) {
            ctx->bits = bits;
            ctx->rate = rate;
            ctx->period_frames = period;
            ctx->period_count = pcnt;
            ctx->dma_started = false;
            ctx->need_reopen = false;
            ctx->epipe_win_count = 0;
            atomic_store(&audio->pcm_bits, bits);
            atomic_fetch_add(&audio->recov_count, 1);
            return true;
        }
    }
    return false;
}

/* On EPIPE/EBADFD, re-prepare directly via ioctl before continuing. */
static bool write_pcm(music_audio_t *audio, playback_ctx_t *ctx, const void *data,
                      unsigned remaining, bool is_audio)
{
    const uint8_t *samples = data;
    unsigned retries = 0;
    unsigned period = ctx->period_frames ? ctx->period_frames : MUSIC_PERIOD;
    if (is_audio)
        record_audio_block(audio, data, remaining, ctx->bits);
    while (remaining) {
        int err = 0;
        int done = write_ioctl_once(audio, pcm_get_file_descriptor(ctx->pcm), samples, remaining, &err);
        if (done < 0 && (err == EPIPE || err == EBADFD || err == ESTRPIPE)) {
            if (err == EPIPE)
                note_epipe(audio, ctx);
            else
                ctx->dma_started = false;
            if (ctx->need_reopen)
                return false;
            if (retries++ < 3 && prepare_pcm(ctx->pcm) == 0) {
                if (err != EPIPE)
                    continue;
                int s_err = 0;
                if (write_silence_raw(audio, ctx->pcm, ctx->bits, period, EPIPE_PAD_PERIODS, &s_err))
                    continue;
                err = s_err;
                if (err == EPIPE)
                    continue;
            }
            ctx->need_reopen = true;
            return false;
        }
        if (done <= 0) {
            atomic_store(&audio->last_errno, err);
            atomic_fetch_add(&audio->writes_err, 1);
            return false;
        }
        atomic_store(&audio->last_ack_frames, (unsigned)done);
        if ((unsigned)done < remaining)
            atomic_fetch_add(&audio->partial_writes, 1);
        atomic_fetch_add(&audio->writes_ok, 1);
        atomic_fetch_add(&audio->frames_written, (unsigned)done);
        remaining -= (unsigned)done;
        samples += frame_bytes(ctx->bits) * (unsigned)done;
    }
    return true;
}

static bool write_silence(music_audio_t *audio, playback_ctx_t *ctx, unsigned periods)
{
    static const int32_t silence[MAX_PERIOD * MUSIC_CHANNELS];
    unsigned period = ctx->period_frames ? ctx->period_frames : MUSIC_PERIOD;
    for (unsigned i = 0; i < periods; ++i) {
        if (!write_pcm(audio, ctx, silence, period, false))
            return false;
    }
    return true;
}

static bool drain_pcm(struct pcm *pcm)
{
    int rc;
    do {
        rc = ioctl(pcm_get_file_descriptor(pcm), SNDRV_PCM_IOCTL_DRAIN);
    } while (rc < 0 && errno == EINTR);
    return rc == 0 || errno == EPIPE;
}

static unsigned read_raw_fixed(decoder_stream_t *ds, int32_t *out_lr, unsigned want)
{
    if (ds->use_mad)
        return mp3_mad_read_s32(&ds->mad, out_lr, want);
    if (ds->use_tremor)
        return ogg_tremor_read_s32(&ds->tremor, out_lr, want);
    if (ds->use_opus)
        return ogg_opus_read_s32(&ds->opus, out_lr, want);
    if (ds->use_aac)
        return aac_m4a_read_s32(&ds->aac, out_lr, want);
    return pcm_aiff_read_s32(&ds->aiff, out_lr, want);
}

static bool decode_block(decoder_stream_t *ds, music_block_t *block, unsigned period_frames)
{
    if (ds->use_mad || ds->use_tremor || ds->use_opus || ds->use_aac || ds->use_aiff) {
        if (ds->src_rate == ds->out_rate || ds->src_rate == 0 || ds->out_rate == 0) {
            block->frames = read_raw_fixed(ds, block->samples, period_frames);
            return true;
        }
        /* Pure integer Q16 linear resampler for non-native sample rates (no soft-float) */
        uint32_t step_q16 = (uint32_t)(((uint64_t)ds->src_rate << 16) / ds->out_rate);
        unsigned out_n = 0;
        if (!ds->res_have_cur) {
            if (read_raw_fixed(ds, ds->res_cur, 1) == 0) {
                block->frames = 0;
                return true;
            }
            ds->res_prev[0] = ds->res_cur[0];
            ds->res_prev[1] = ds->res_cur[1];
            ds->res_have_cur = true;
        }
        while (out_n < period_frames) {
            while (ds->res_phase_q16 >= 65536u) {
                ds->res_phase_q16 -= 65536u;
                ds->res_prev[0] = ds->res_cur[0];
                ds->res_prev[1] = ds->res_cur[1];
                if (read_raw_fixed(ds, ds->res_cur, 1) == 0) {
                    block->frames = out_n;
                    return true;
                }
            }
            uint32_t f = ds->res_phase_q16;
            int64_t l = ds->res_prev[0] + (((int64_t)(ds->res_cur[0] - ds->res_prev[0]) * (int64_t)f) >> 16);
            int64_t r = ds->res_prev[1] + (((int64_t)(ds->res_cur[1] - ds->res_prev[1]) * (int64_t)f) >> 16);
            block->samples[2u * out_n + 0u] = (int32_t)l;
            block->samples[2u * out_n + 1u] = (int32_t)r;
            ds->res_phase_q16 += step_q16;
            out_n++;
        }
        block->frames = out_n;
        return true;
    }
    ma_uint64 frames = 0;
    ma_result result = ma_decoder_read_pcm_frames(&ds->decoder, block->samples, period_frames, &frames);
    bool ok = result == MA_SUCCESS || result == MA_AT_END;
    block->frames = ok ? (unsigned)frames : 0;
    return ok;
}

static unsigned track_duration(const char *path, ma_decoder *decoder, unsigned rate)
{
    const char *ext = strrchr(path, '.');
    ma_uint64 frames = 0;
    if (ext && !strcasecmp(ext, ".mp3"))
        return music_mp3_duration(path);
    if (ext && !strcasecmp(ext, ".ogg"))
        return music_ogg_duration(path);
    if (ext && !strcasecmp(ext, ".opus"))
        return ogg_opus_duration(path, NULL);
    if (ext && (!strcasecmp(ext, ".m4a") || !strcasecmp(ext, ".aac")))
        return aac_m4a_duration(path, !strcasecmp(ext, ".m4a"), NULL, NULL);
    if (ext && (!strcasecmp(ext, ".aiff") || !strcasecmp(ext, ".aif")))
        return pcm_aiff_duration(path, NULL, NULL, NULL);
    if (ext && (!strcasecmp(ext, ".wav") || !strcasecmp(ext, ".flac")) &&
        ma_decoder_get_length_in_pcm_frames(decoder, &frames) == MA_SUCCESS)
        return (unsigned)((frames + rate - 1) / rate);
    return 0;
}

static bool ring_init(decode_ring_t *ring)
{
    memset(ring, 0, sizeof(*ring));
    pthread_condattr_t attr;
    if (pthread_mutex_init(&ring->mu, NULL) != 0)
        return false;
    if (pthread_condattr_init(&attr) != 0) {
        pthread_mutex_destroy(&ring->mu);
        return false;
    }
    pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
    bool ok = pthread_cond_init(&ring->can_read, &attr) == 0 &&
              pthread_cond_init(&ring->can_write, &attr) == 0;
    pthread_condattr_destroy(&attr);
    if (!ok) {
        pthread_mutex_destroy(&ring->mu);
        return false;
    }
    return true;
}

static void ring_destroy(decode_ring_t *ring)
{
    free(ring->path);
    ring->path = NULL;
    free(ring->cue); ring->cue=NULL;
    pthread_cond_destroy(&ring->can_read);
    pthread_cond_destroy(&ring->can_write);
    pthread_mutex_destroy(&ring->mu);
}

static void *decode_worker(void *data)
{
    decode_ring_t *ring = data;
    /* Playback runs SCHED_RR 20. Decode runs SCHED_OTHER at high nice (-10)
     * so it stays ahead of UI (0) and background I/O (+10) without starving
     * UI in long RT bursts or triggering ALSA underrun popping. */
    setpriority(PRIO_PROCESS, 0, -10);
    decoder_stream_t *ds = calloc(1, sizeof(*ds));
    unsigned rate = MUSIC_RATE;
    unsigned period_frames = MUSIC_PERIOD;
    if (!ds || !ring->path || open_decoder_stream(ring->path, ds, &rate, &period_frames) != MA_SUCCESS) {
        if (ds)
            free(ds);
        pthread_mutex_lock(&ring->mu);
        ring->open_failed = true;
        ring->done = true;
        pthread_cond_broadcast(&ring->can_read);
        pthread_mutex_unlock(&ring->mu);
        return NULL;
    }

    unsigned dur = track_duration(ring->path, &ds->decoder, rate);
    ma_uint64 physical = (ma_uint64)dur*rate;
    const char *ext=strrchr(ring->path,'.');
    ma_uint64 exact=0;
    if (ext && (!strcasecmp(ext,".flac") || !strcasecmp(ext,".wav")) &&
        ma_decoder_get_length_in_pcm_frames(&ds->decoder,&exact)==MA_SUCCESS && exact)
        physical=exact;
    ma_uint64 segment_start=(ma_uint64)ring->ref.start_frame*rate/75u;
    ma_uint64 segment_end=ring->ref.end_frame ? (ma_uint64)ring->ref.end_frame*rate/75u : physical;
    if (physical && (!segment_end || segment_end>physical)) segment_end=physical;
    if (ring->ref.number && (segment_end<=segment_start || !rate)) {
        close_decoder_stream(ds);free(ds);
        pthread_mutex_lock(&ring->mu);
        ring->open_failed=ring->done=true;
        pthread_cond_broadcast(&ring->can_read);
        pthread_mutex_unlock(&ring->mu);
        return NULL;
    }
    atomic_store(&ring->audio->source_duration_ms,(unsigned)(physical*1000/rate));
    atomic_store(&ring->audio->segment_start_ms,(unsigned)(segment_start*1000/rate));
    atomic_store(&ring->audio->segment_end_ms,(unsigned)(segment_end*1000/rate));
    atomic_store(&ring->audio->duration,segment_end>segment_start ?
                 (unsigned)((segment_end-segment_start+rate-1)/rate) : dur);
    sonix_tags_t tags = {0};
    sonix_tags_read(ring->path, &tags);
    ma_uint64 start_frame = 0;
    ma_uint64 target=segment_start+(ma_uint64)ring->seek_ms*rate/1000u;
    if (ring->ref.number && target>=segment_end) target=segment_end-1;
    if (target > 0) {
        if (!physical || target < physical) {
            uint64_t src_target = (ds->src_rate && ds->out_rate && ds->src_rate != ds->out_rate)
                ? (target * (uint64_t)ds->src_rate) / (uint64_t)ds->out_rate
                : target;
            bool seek_ok = ds->use_mad
                ? mp3_mad_seek_frame(&ds->mad, src_target)
                : (ds->use_tremor
                    ? ogg_tremor_seek_frame(&ds->tremor, src_target)
                    : (ds->use_opus
                        ? ogg_opus_seek_frame(&ds->opus, src_target)
                        : (ds->use_aac
                            ? aac_m4a_seek_frame(&ds->aac, src_target)
                            : (ds->use_aiff
                                ? pcm_aiff_seek_frame(&ds->aiff, src_target)
                                : (ma_decoder_seek_to_pcm_frame(&ds->decoder, target) == MA_SUCCESS)))));
            if (seek_ok)
                start_frame = target;
            else if (ring->ref.number) {
                close_decoder_stream(ds);free(ds);
                pthread_mutex_lock(&ring->mu);
                ring->open_failed=ring->done=true;
                pthread_cond_broadcast(&ring->can_read);
                pthread_mutex_unlock(&ring->mu);
                return NULL;
            }
        }
    }
    pthread_mutex_lock(&ring->mu);
    ring->rate = rate;
    ring->period_frames = period_frames;
    ring->start_frame = start_frame;
    ring->physical_frames=physical;
    ring->segment_start=segment_start;
    ring->segment_end=segment_end;
    ring->rg_gain_db = tags.has_rg ? tags.rg_gain_db : 0.0f;
    ring->rg_peak = tags.has_rg ? tags.rg_peak : 0.0f;
    pthread_mutex_unlock(&ring->mu);

    music_block_t blk;
    uint64_t decode_total_us = 0;
    unsigned prior_decode_ms = atomic_load(&ring->audio->decode_ms);
    for (;;) {
        uint64_t decode_start = now_us();
        bool ok = decode_block(ds, &blk, period_frames);
        unsigned decode_us = (unsigned)(now_us() - decode_start);
        decode_total_us += decode_us;
        atomic_store_explicit(&ring->audio->decode_ms,
                              prior_decode_ms + (unsigned)(decode_total_us / 1000u),
                              memory_order_relaxed);
        atomic_fetch_add_explicit(&ring->audio->decode_blocks, 1, memory_order_relaxed);
        atomic_max_u32(&ring->audio->decode_max_us, decode_us);
        pthread_mutex_lock(&ring->mu);
        while (ring->count == DECODE_RING_BLOCKS && !ring->abort)
            pthread_cond_wait(&ring->can_write, &ring->mu);
        if (ring->abort) {
            pthread_mutex_unlock(&ring->mu);
            break;
        }
        if (!ok || blk.frames == 0) {
            ring->decoded_ok = ok;
            ring->done = true;
            pthread_cond_broadcast(&ring->can_read);
            pthread_mutex_unlock(&ring->mu);
            break;
        }
        ring->slots[ring->head] = blk;
        ring->head = (ring->head + 1u) % DECODE_RING_BLOCKS;
        ++ring->count;
        pthread_cond_signal(&ring->can_read);
        pthread_mutex_unlock(&ring->mu);
    }

    close_decoder_stream(ds);
    free(ds);
    return NULL;
}

static bool ring_start_track(decode_ring_t *ring, music_audio_t *audio,
                             const char *path, unsigned seek_ms)
{
    free(ring->path);ring->path=NULL;
    free(ring->cue);ring->cue=NULL;
    memset(&ring->ref,0,sizeof ring->ref);
    char cue_path[1024];unsigned number;
    const char *media=path;
    if (epass_cue_ref_id(path,cue_path,sizeof cue_path,&number)) {
        if (!epass_cue_ref_resolve(path,&ring->ref)) return false;
        ring->cue=malloc(sizeof *ring->cue);
        if (!ring->cue || !epass_cue_read(cue_path,ring->cue)) {
            free(ring->cue);ring->cue=NULL;return false;
        }
        media=ring->ref.audio;
    }
    ring->path = strdup(media);
    if (!ring->path)
        return false;
    ring->head = 0;
    ring->tail = 0;
    ring->count = 0;
    ring->done = false;
    ring->decoded_ok = true;
    ring->open_failed = false;
    ring->abort = false;
    ring->seek_ms = seek_ms;
    ring->start_frame = 0;
    ring->audio = audio;
    pthread_attr_t attr;
    struct sched_param normal = {.sched_priority = 0};
    bool attr_ok = pthread_attr_init(&attr) == 0;
    if (attr_ok) {
        attr_ok = pthread_attr_setinheritsched(&attr, PTHREAD_EXPLICIT_SCHED) == 0 &&
                  pthread_attr_setschedpolicy(&attr, SCHED_OTHER) == 0 &&
                  pthread_attr_setschedparam(&attr, &normal) == 0;
        if (attr_ok)
            ring->thread_active = pthread_create(&ring->thread, &attr,
                                                  decode_worker, ring) == 0;
        pthread_attr_destroy(&attr);
    }
    if (!ring->thread_active) {
        free(ring->path);
        ring->path = NULL;
    }
    return ring->thread_active;
}

static void ring_stop_track(decode_ring_t *ring)
{
    if (ring->thread_active) {
        pthread_mutex_lock(&ring->mu);
        ring->abort = true;
        pthread_cond_broadcast(&ring->can_write);
        pthread_cond_broadcast(&ring->can_read);
        pthread_mutex_unlock(&ring->mu);
        pthread_join(ring->thread, NULL);
        ring->thread_active = false;
    }
    free(ring->path);
    ring->path = NULL;
}

static void ab_clear(music_audio_t *audio)
{
    atomic_store(&audio->ab_end_ms,0);
    atomic_store(&audio->ab_start_plus_one,0);
}

/* Stay on the existing fade/seek path. Only lock once per loop, never per PCM block. */
static void ab_repeat(music_audio_t *audio,unsigned *pending)
{
    pthread_mutex_lock(&audio->queue_mu);
    unsigned start=atomic_load(&audio->ab_start_plus_one);
    unsigned end=atomic_load(&audio->ab_end_ms);
    unsigned cur=atomic_load(&audio->current_track);
    if(start && end && cur<audio->queue_count && atomic_load(&audio->elapsed_ms)>=end &&
       atomic_load(&audio->requested_track)==MUSIC_NO_TRACK && !atomic_load(&audio->stop)) {
        audio->pending_seek_ms=start-1;
        *pending=cur;
    }
    pthread_mutex_unlock(&audio->queue_mu);
}

void music_audio_clear_ab(music_audio_t *audio)
{
    if (!audio->queue_mu_ready)
        return;
    pthread_mutex_lock(&audio->queue_mu);
    ab_clear(audio);
    pthread_mutex_unlock(&audio->queue_mu);
}

bool music_audio_set_ab(music_audio_t *audio, unsigned start, unsigned end, unsigned position, bool seek)
{
    if (!audio->queue_mu_ready || !audio->active || end <= start || end-start < 1000)
        return false;
    pthread_mutex_lock(&audio->queue_mu);
    unsigned cur = atomic_load(&audio->current_track);
    bool ok = cur < audio->queue_count && atomic_load(&audio->running);
    if (ok) {
        atomic_store(&audio->ab_end_ms,0);
        atomic_store(&audio->ab_start_plus_one,start+1);
        atomic_store(&audio->ab_end_ms,end);
        if (seek) {
            audio->pending_seek_ms = position >= start && position < end ? position : start;
            atomic_store(&audio->requested_track,cur);
        }
    }
    pthread_mutex_unlock(&audio->queue_mu);
    return ok;
}

ab_result_t music_audio_mark_ab(music_audio_t *audio)
{
    if (!audio->queue_mu_ready || !audio->active) return AB_UNAVAILABLE;
    pthread_mutex_lock(&audio->queue_mu);
    unsigned cur=atomic_load(&audio->current_track);
    unsigned pos=atomic_load(&audio->elapsed_ms);
    unsigned start=atomic_load(&audio->ab_start_plus_one);
    int state=atomic_load(&audio->state);
    ab_result_t result=AB_UNAVAILABLE;
    if(atomic_load(&audio->ab_end_ms)) {
        ab_clear(audio);
        result=AB_CANCELLED;
    } else if(cur<audio->queue_count && (state==MUSIC_PLAYING || state==MUSIC_PAUSED) &&
              atomic_load(&audio->requested_track)==MUSIC_NO_TRACK) {
        if(!start) {
            atomic_store(&audio->ab_start_plus_one,pos+1);
            result=AB_MARKED;
        } else if(pos<=start-1 || pos-(start-1)<1000) {
            result=AB_SHORT;
        } else {
            atomic_store(&audio->ab_end_ms,pos);
            audio->pending_seek_ms=start-1;
            atomic_store(&audio->requested_track,cur);
            result=AB_LOOPING;
        }
    }
    pthread_mutex_unlock(&audio->queue_mu);
    return result;
}

static void take_request(music_audio_t *audio, unsigned *pending)
{
    unsigned request = atomic_exchange(&audio->requested_track, MUSIC_NO_TRACK);
    if (request != MUSIC_NO_TRACK)
        *pending = request;
}

static bool ring_wait_prefill(decode_ring_t *ring, music_audio_t *audio, unsigned *pending)
{
    pthread_mutex_lock(&ring->mu);
    while (!ring->abort && !ring->done && ring->count < PREFILL_BLOCKS) {
        if (atomic_load(&audio->stop)) {
            ring->abort = true;
            break;
        }
        take_request(audio, pending);
        if (*pending != MUSIC_NO_TRACK) {
            ring->abort = true;
            break;
        }
        struct timespec deadline = mono_deadline_ms(20);
        pthread_cond_timedwait(&ring->can_read, &ring->mu, &deadline);
    }
    bool failed = ring->open_failed;
    pthread_mutex_unlock(&ring->mu);
    return !failed;
}

static bool ring_pop_block(decode_ring_t *ring, music_block_t *out, bool *decoded_ok)
{
    pthread_mutex_lock(&ring->mu);
    while (ring->count == 0 && !ring->done && !ring->abort)
    {
        atomic_fetch_add(&ring->audio->decode_waits, 1);
        uint64_t wait_start = now_us();
        pthread_cond_wait(&ring->can_read, &ring->mu);
        unsigned wait_us = (unsigned)(now_us() - wait_start);
        atomic_fetch_add_explicit(&ring->audio->decode_wait_ms, (wait_us + 500u) / 1000u,
                                  memory_order_relaxed);
        atomic_max_u32(&ring->audio->decode_wait_max_us, wait_us);
    }
    if (ring->count == 0) {
        out->frames = 0;
        *decoded_ok = ring->decoded_ok;
        pthread_mutex_unlock(&ring->mu);
        return false;
    }
    *out = ring->slots[ring->tail];
    ring->tail = (ring->tail + 1u) % DECODE_RING_BLOCKS;
    --ring->count;
    atomic_store_explicit(&ring->audio->ring_fill_pct,
                          (ring->count * 100u) / DECODE_RING_BLOCKS,
                          memory_order_relaxed);
    *decoded_ok = ring->decoded_ok;
    if (ring->count <= DECODE_LOW_WATER)
        pthread_cond_signal(&ring->can_write);
    pthread_mutex_unlock(&ring->mu);
    return true;
}

static void fill_test_tone(int32_t *stereo, unsigned frames, unsigned *phase)
{
    static int32_t lut[TONE_CYCLE];
    static bool lut_ready;
    if (!lut_ready) {
        for (unsigned i = 0; i < TONE_CYCLE; ++i) {
            double s = sin(6.28318530717958647692 * (double)i / (double)TONE_CYCLE);
            lut[i] = (int32_t)(s * (double)0x40000000);
        }
        lut_ready = true;
    }
    unsigned p = *phase;
    for (unsigned i = 0; i < frames; ++i) {
        int32_t v = lut[p];
        stereo[2 * i] = v;
        stereo[2 * i + 1] = v;
        if (++p == TONE_CYCLE)
            p = 0;
    }
    *phase = p;
}

static void update_sample_peak(music_audio_t *audio, const int32_t *src, unsigned frames)
{
    uint32_t peak = 0;
    for (unsigned i = 0; i < frames * MUSIC_CHANNELS; i += 16) {
        int32_t v = src[i];
        uint32_t mag = v < 0 ? (uint32_t)(-(int64_t)v) : (uint32_t)v;
        if (mag > peak)
            peak = mag;
    }
    unsigned scaled = (unsigned)((uint64_t)peak >> 23);
    if (scaled > 100)
        scaled = 100;
    unsigned prev = atomic_load(&audio->sample_peak);
    unsigned smooth = scaled >= prev ? scaled : (prev * 3u + scaled) / 4u;
    atomic_store(&audio->sample_peak, smooth);
}

static void publish_vis_snapshot(music_audio_t *audio, const int32_t *src,
                                 unsigned frames, unsigned rate)
{
    if (!audio || !atomic_load(&audio->vis_enabled) || !audio->vis_ring || !src || frames == 0)
        return;
    uint32_t w = atomic_load_explicit(&audio->vis_write_pos, memory_order_relaxed);
    const unsigned mask = MUSIC_VIS_RING_FRAMES - 1u;
    for (unsigned i = 0; i < frames; ++i) {
        unsigned dst_i = (w + i) & mask;
        audio->vis_ring[2u * dst_i + 0u] = (int16_t)(src[2u * i + 0u] >> 16);
        audio->vis_ring[2u * dst_i + 1u] = (int16_t)(src[2u * i + 1u] >> 16);
    }
    atomic_store_explicit(&audio->vis_cur_rate, rate, memory_order_relaxed);
    atomic_store_explicit(&audio->vis_write_pos, w + frames, memory_order_release);
}

/* Called only on the boundary block. The CUE was parsed before decoding,
 * so the RT playback thread does no filesystem I/O here. */
static bool cue_contiguous(music_audio_t *audio,decode_ring_t *ring,
                           unsigned rate,bool commit,ma_uint64 *start,ma_uint64 *end)
{
    if (!ring->cue || !ring->ref.number || atomic_load(&audio->ab_end_ms) ||
        atomic_load(&audio->stop_after_current) || atomic_load(&audio->requested_track)!=MUSIC_NO_TRACK)
        return false;
    bool ok=false;
    pthread_mutex_lock(&audio->queue_mu);
    if (audio->mode==PLAY_MODE_REPEAT_ONE || audio->priority_next<audio->queue_count ||
        !audio->play_order || audio->order_pos+1>=audio->queue_count) goto done;
    unsigned idx=audio->play_order[audio->order_pos+1];
    if (idx>=audio->queue_count) goto done;
    const char *id=audio->queue_paths[idx];
    char cue[1024];unsigned number;
    if (!epass_cue_ref_id(id,cue,sizeof cue,&number) || strcmp(cue,ring->ref.cue)) goto done;
    for (size_t i=1;i<ring->cue->count;i++) {
        epass_cue_track_t *previous=&ring->cue->tracks[i-1], *next=&ring->cue->tracks[i];
        if (previous->number!=ring->ref.number || next->number!=number ||
            strcmp(previous->file,next->file)) continue;
        ma_uint64 boundary=(ma_uint64)next->frame*rate/75u;
        if (boundary!=*end) break;
        ma_uint64 limit=ring->physical_frames;
        if (i+1<ring->cue->count && !strcmp(next->file,ring->cue->tracks[i+1].file))
            limit=(ma_uint64)ring->cue->tracks[i+1].frame*rate/75u;
        if (ring->physical_frames && limit>ring->physical_frames) limit=ring->physical_frames;
        if (limit<=boundary) break;
        if (commit) {
            ring->ref.number=number;
            *start=boundary;*end=limit;
            ++audio->order_pos;
            snprintf(audio->active_path,sizeof audio->active_path,"%s",id);
            atomic_store(&audio->segment_start_ms,(unsigned)(boundary*1000/rate));
            atomic_store(&audio->segment_end_ms,(unsigned)(limit*1000/rate));
            atomic_store(&audio->duration,(unsigned)((limit-boundary+rate-1)/rate));
            atomic_store(&audio->elapsed,0);atomic_store(&audio->elapsed_ms,0);
            ab_clear(audio);
            atomic_store(&audio->current_track,idx);
            atomic_fetch_add(&audio->track_seq,1);
        }
        ok=true;break;
    }
done:
    pthread_mutex_unlock(&audio->queue_mu);
    return ok;
}

static playback_state_t stream_track(music_audio_t *audio, decode_ring_t *ring,
                                     playback_ctx_t *ctx, unsigned *pending)
{
    union {
        int32_t words[MAX_PERIOD * MUSIC_CHANNELS];
        int16_t halfwords[MAX_PERIOD * MUSIC_CHANNELS];
    } output;
    if (!ring_wait_prefill(ring, audio, pending))
        return MUSIC_BAD_FILE;
    if (*pending != MUSIC_NO_TRACK || atomic_load(&audio->stop))
        return MUSIC_FINISHED;

    pthread_mutex_lock(&ring->mu);
    unsigned rate = ring->rate ? ring->rate : MUSIC_RATE;
    unsigned period_frames = ring->period_frames ? ring->period_frames : MUSIC_PERIOD;
    ma_uint64 total = ring->start_frame;
    ma_uint64 segment_start=ring->segment_start,segment_end=ring->segment_end;
    float rg_gain_db = ring->rg_gain_db;
    float rg_peak = ring->rg_peak;
    pthread_mutex_unlock(&ring->mu);

    if (!ctx->pcm || ctx->rate != rate || ctx->period_frames != period_frames) {
        if (ctx->pcm) {
            pcm_close(ctx->pcm);
            ctx->pcm = NULL;
        }
        ctx->rate = rate;
        ctx->period_frames = period_frames;
        ctx->dma_started = false;
        ctx->need_reopen = false;
        ctx->epipe_win_count = 0;
        ctx->pcm = open_playback(audio, ctx->card, rate, period_frames, &ctx->bits, &ctx->period_count);
        if (!ctx->pcm)
            return MUSIC_PCM_ERROR;
    }
    atomic_store(&audio->pcm_bits, ctx->bits);
    atomic_store(&audio->pcm_rate, ctx->rate);
    unsigned base_ms = 341u;
    uint32_t vis_smooth_q8 = 325u << 8;
    if (rate > 0) {
        unsigned pcnt = ctx->period_count ? ctx->period_count : PCM_PERIOD_COUNT;
        base_ms = (unsigned)(((uint64_t)pcnt * period_frames * 1000ULL) / rate);
        if (base_ms > 450u)
            base_ms = 450u;
        unsigned ui_comp = atomic_load_explicit(&audio->vis_ui_comp_ms, memory_order_relaxed);
        unsigned init_ms = base_ms > ui_comp ? (base_ms - ui_comp) : 0u;
        vis_smooth_q8 = init_ms << 8;
        atomic_store_explicit(&audio->vis_base_delay_ms, base_ms, memory_order_relaxed);
        atomic_store_explicit(&audio->vis_auto_delay_ms, init_ms, memory_order_relaxed);
        atomic_store_explicit(&audio->vis_calib_delta_ms, (int)init_ms - (int)base_ms, memory_order_relaxed);
    }
    atomic_store_explicit(&audio->vis_write_pos, 0, memory_order_relaxed);

    bool decoded_ok = true;
    music_block_t current, next;
    if (!ring_pop_block(ring, &current, &decoded_ok) || !current.frames)
        return MUSIC_BAD_FILE;
    ring_pop_block(ring, &next, &decoded_ok);

    if (!ctx->dma_started) {
        if (prepare_pcm(ctx->pcm) != 0 && !recover_pcm(audio, ctx))
            return MUSIC_PCM_ERROR;
        if (!write_silence(audio, ctx, START_PERIODS))
            return MUSIC_PCM_ERROR;
        ctx->dma_started = true;
        atomic_store(&audio->prestart_ok, 1);
    }

    atomic_store(&audio->elapsed_ms, (unsigned)(((total-segment_start) * 1000ULL) / rate));
    atomic_store(&audio->elapsed, (unsigned)((total-segment_start) / rate));

    music_gain_t gain = {0};
    unsigned volume = UINT_MAX;
    bool rg_on = atomic_load(&audio->rg_enabled);
    int32_t volume_gain = 0;
    unsigned vis_calib_tick = 0;
    unsigned tone_phase = 0;
    int32_t tone_buf[MAX_PERIOD * MUSIC_CHANNELS];
    for (;;) {
        take_request(audio, pending);
        bool switching = *pending != MUSIC_NO_TRACK;
        bool stop = atomic_load(&audio->stop);
        bool pause = atomic_load(&audio->pause);
        if ((stop || switching) && gain.current == 0)
            break;
        if (pause && gain.current == 0) {
            atomic_store(&audio->sample_peak, 0);
            atomic_store(&audio->state, MUSIC_PAUSED);
            if (!ctx->dma_started) {
                sleep_ms(10);
                continue;
            }
            if (!write_silence(audio, ctx, 1)) {
                if (!ctx->need_reopen || !recover_pcm(audio, ctx))
                    return MUSIC_PCM_ERROR;
            }
            continue;
        }

        unsigned requested_volume = atomic_load(&audio->volume);
        bool requested_rg = atomic_load(&audio->rg_enabled);
        if (requested_volume != volume || requested_rg != rg_on) {
            volume = requested_volume;
            rg_on = requested_rg;
            volume_gain = rg_on ? music_volume_gain_rg(volume, rg_gain_db, rg_peak)
                                : music_volume_gain_rg(volume, 0.0f, 0.0f);
        }
        bool tone_active = atomic_load(&audio->test_tone);
        unsigned frames = tone_active ? period_frames : current.frames;
        bool boundary_block=ring->ref.number && segment_end &&
                            total+frames>=segment_end && !tone_active;
        if (boundary_block) frames=(unsigned)(segment_end-total);
        if (!frames) break;
        bool continuous=boundary_block && !stop && !pause && !switching &&
                        cue_contiguous(audio,ring,rate,false,&segment_start,&segment_end);
        const int32_t *src = current.samples;
        if (tone_active) {
            fill_test_tone(tone_buf, frames, &tone_phase);
            src = tone_buf;
        }
        update_sample_peak(audio, src, frames);
        publish_vis_snapshot(audio, src, frames, rate);
        bool last = (!tone_active && next.frames == 0 && frames==current.frames) ||
                    (boundary_block && !continuous);
        unsigned lead = 0;
        unsigned bits = ctx->bits;
        void *samples = bits == 24 ? (void *)output.words : (void *)output.halfwords;
        if (last && !stop && !pause && !switching && gain.current == 0 && frames >= 2) {
            lead = frames / 2;
            music_gain_target(&gain, volume_gain, lead);
            music_gain_apply(&gain, src, samples, lead, bits);
        }
        bool tail = last || (!tone_active && !continuous && next.frames < period_frames && gain.current != 0);
        unsigned ramp_frames = boundary_block && !continuous ? frames-lead :
                               tail ? frames-lead+next.frames : FADE_FRAMES;
        music_gain_target(&gain, stop || pause || tail || switching ? 0 : volume_gain, ramp_frames);
        music_gain_apply(&gain, src + lead * MUSIC_CHANNELS,
                         (uint8_t *)samples + lead * frame_bytes(bits), frames - lead, bits);
        if (!write_pcm(audio, ctx, samples, frames, true)) {
            if (!ctx->need_reopen || !recover_pcm(audio, ctx))
                return MUSIC_PCM_ERROR;
            continue;
        }
        ctx->dma_started = true;
        if (ctx->need_reopen && !recover_pcm(audio, ctx))
            return MUSIC_PCM_ERROR;

        if (!pause && !stop && rate > 0 && (++vis_calib_tick & 7u) == 0u) {
            snd_pcm_sframes_t hw_delay = 0;
            if (ioctl(pcm_get_file_descriptor(ctx->pcm), SNDRV_PCM_IOCTL_DELAY, &hw_delay) == 0 &&
                hw_delay >= 0) {
                unsigned hw_ms = (unsigned)(((uint64_t)hw_delay * 1000ULL) / rate);
                unsigned ui_comp = atomic_load_explicit(&audio->vis_ui_comp_ms, memory_order_relaxed);
                unsigned target_ms = hw_ms > ui_comp ? (hw_ms - ui_comp) : 0u;
                if (target_ms <= 450u) {
                    int32_t target_q8 = (int32_t)(target_ms << 8);
                    vis_smooth_q8 = (uint32_t)((int32_t)vis_smooth_q8 + ((target_q8 - (int32_t)vis_smooth_q8) >> 3));
                    unsigned smoothed = (vis_smooth_q8 + 128u) >> 8;
                    atomic_store_explicit(&audio->vis_auto_delay_ms, smoothed, memory_order_relaxed);
                    atomic_store_explicit(&audio->vis_calib_delta_ms,
                                          (int)smoothed - (int)base_ms, memory_order_relaxed);
                }
            }
        }

        total += frames;
        atomic_store(&audio->elapsed_ms, (unsigned)(((total-segment_start) * 1000ULL) / rate));
        atomic_store(&audio->elapsed, (unsigned)((total-segment_start) / rate));
        atomic_store(&audio->state, switching ? MUSIC_SWITCHING : MUSIC_PLAYING);
        unsigned boundary=atomic_load_explicit(&audio->ab_end_ms,memory_order_relaxed);
        if (boundary && !switching && !stop && !pause &&
            atomic_load_explicit(&audio->elapsed_ms,memory_order_relaxed)>=boundary)
            ab_repeat(audio,pending);
        if (boundary_block) {
            if (!continuous || *pending!=MUSIC_NO_TRACK ||
                !cue_contiguous(audio,ring,rate,true,&segment_start,&segment_end)) break;
        } else if (last) break;

        if (!tone_active) {
            if (frames<current.frames) {
                current.frames-=frames;
                memmove(current.samples,current.samples+(size_t)frames*MUSIC_CHANNELS,
                        (size_t)current.frames*MUSIC_CHANNELS*sizeof current.samples[0]);
            } else {
                current = next;
                ring_pop_block(ring, &next, &decoded_ok);
                if (!current.frames) break;
            }
        }
    }
    return decoded_ok || *pending != MUSIC_NO_TRACK || atomic_load(&audio->stop)
               ? MUSIC_FINISHED : MUSIC_BAD_FILE;
}

static unsigned next_auto_track_locked(music_audio_t *audio, unsigned current_index)
{
    if (!audio->queue_count || !audio->play_order)
        return MUSIC_NO_TRACK;
    play_mode_t mode = audio->mode;
    if (audio->priority_next < audio->queue_count) {
        unsigned wanted = audio->priority_next;
        audio->priority_next = MUSIC_NO_TRACK;
        for (unsigned i = 0; i < audio->queue_count; ++i)
            if (audio->play_order[i] == wanted) {
                audio->order_pos = i;
                return wanted;
            }
    }
    if (mode == PLAY_MODE_REPEAT_ONE)
        return current_index < audio->queue_count ? current_index : audio->play_order[0];
    if (audio->order_pos + 1 < audio->queue_count) {
        ++audio->order_pos;
        return audio->play_order[audio->order_pos];
    }
    if (mode == PLAY_MODE_REPEAT_ALL) {
        audio->order_pos = 0;
        return audio->play_order[0];
    }
    if (mode == PLAY_MODE_SHUFFLE_REPEAT) {
        rebuild_order_locked(audio, current_index, true);
        return audio->play_order[0];
    }
    return MUSIC_NO_TRACK;
}

static playback_state_t run_playlist(music_audio_t *audio, playback_ctx_t *ctx)
{
    decode_ring_t *ring = calloc(1, sizeof(*ring));
    if (!ring || !ring_init(ring)) {
        free(ring);
        return MUSIC_PCM_ERROR;
    }
    ctx->dma_started = false;
    atomic_store(&audio->pcm_bits, ctx->bits);

    unsigned pending = MUSIC_NO_TRACK;
    while (!atomic_load(&audio->stop)) {
        take_request(audio, &pending);
        if (pending == MUSIC_NO_TRACK) {
            if (ctx->dma_started) {
                if ((!write_silence(audio, ctx, 2) || !drain_pcm(ctx->pcm)) && !recover_pcm(audio, ctx)) {
                    ring_destroy(ring);
                    free(ring);
                    return MUSIC_PCM_ERROR;
                }
                ctx->dma_started = false;
            }
            sleep_ms(10);
            continue;
        }

        unsigned index = pending;
        pending = MUSIC_NO_TRACK;

        pthread_mutex_lock(&audio->queue_mu);
        char *track_path = (index < audio->queue_count && audio->queue_paths[index])
                               ? strdup(audio->queue_paths[index])
                               : NULL;
        unsigned seek_ms = audio->pending_seek_ms;
        audio->pending_seek_ms = 0;
        if (track_path)
            snprintf(audio->active_path, sizeof(audio->active_path), "%s", track_path);
        else
            audio->active_path[0] = '\0';
        pthread_mutex_unlock(&audio->queue_mu);

        if (!track_path) {
            atomic_store(&audio->state, MUSIC_BAD_FILE);
            continue;
        }

        atomic_store(&audio->current_track, index);
        atomic_store(&audio->elapsed, seek_ms / 1000u);
        atomic_store(&audio->elapsed_ms, seek_ms);
        atomic_store(&audio->duration, 0);
        atomic_store(&audio->segment_start_ms,0);
        atomic_store(&audio->segment_end_ms,0);
        atomic_store(&audio->source_duration_ms,0);
        atomic_store(&audio->sample_peak, 0);
        atomic_store(&audio->state, MUSIC_LOADING);
        atomic_fetch_add(&audio->track_seq, 1);

        if (!ring_start_track(ring, audio, track_path, seek_ms)) {
            free(track_path);
            atomic_store(&audio->state, MUSIC_BAD_FILE);
            continue;
        }
        free(track_path);

        playback_state_t state = stream_track(audio, ring, ctx, &pending);
        ring_stop_track(ring);
        if (state == MUSIC_PCM_ERROR) {
            ring_destroy(ring);
            free(ring);
            return state;
        }
        if (atomic_load(&audio->stop))
            break;
        if (pending == MUSIC_NO_TRACK && state == MUSIC_FINISHED) {
            ab_clear(audio);
            if (atomic_exchange(&audio->stop_after_current, false)) {
                pending = MUSIC_NO_TRACK;
            } else {
                pthread_mutex_lock(&audio->queue_mu);
                pending = next_auto_track_locked(audio, atomic_load(&audio->current_track));
                pthread_mutex_unlock(&audio->queue_mu);
            }
        }
        atomic_store(&audio->state, pending == MUSIC_NO_TRACK ? state : MUSIC_SWITCHING);

        if (ctx->dma_started) {
            if (!write_silence(audio, ctx, 2) || !drain_pcm(ctx->pcm)) {
                if (!recover_pcm(audio, ctx)) {
                    ring_destroy(ring);
                    free(ring);
                    return MUSIC_PCM_ERROR;
                }
            }
            ctx->dma_started = false;
        }
    }

    if (ctx->dma_started) {
        if (!write_silence(audio, ctx, 2) || !drain_pcm(ctx->pcm)) {
            ring_destroy(ring);
            free(ring);
            return MUSIC_PCM_ERROR;
        }
        ctx->dma_started = false;
    }
    ring_destroy(ring);
    free(ring);
    return MUSIC_FINISHED;
}

static void *playback_worker(void *data)
{
    music_audio_t *audio = data;
    struct sched_param sp = {.sched_priority = 20};
    if (pthread_setschedparam(pthread_self(), SCHED_RR, &sp) != 0)
        setpriority(PRIO_PROCESS, 0, -15);

    playback_state_t state = MUSIC_NO_CARD;
    if (audio->focus_fd < 0)
        audio->focus_fd = epass_audio_acquire();
    int card = audio->focus_fd < 0 ? -1 : music_codec_card();
    if (audio->focus_fd < 0)
        state = MUSIC_AUDIO_BUSY;
    if (card >= 0 && !atomic_load(&audio->stop)) {
        playback_ctx_t ctx = {.card = (unsigned)card};
        /* Wait for the decoder's actual format, never speculatively open 48 kHz. */
        if (audio->idle_pcm) {
            if (audio->idle_card == ctx.card &&
                !(audio->idle_bits != 16 && atomic_load(&audio->force_16bit))) {
                ctx.pcm = audio->idle_pcm;
                ctx.rate = audio->idle_rate;
                ctx.bits = audio->idle_bits;
                ctx.period_frames = audio->idle_period;
                ctx.period_count = audio->idle_count;
            } else
                pcm_close(audio->idle_pcm);
            audio->idle_pcm = NULL;
        }
        state = run_playlist(audio, &ctx);
        if (ctx.pcm && audio->keep_pcm && state != MUSIC_PCM_ERROR && !ctx.need_reopen) {
            audio->idle_pcm = ctx.pcm;
            audio->idle_card = ctx.card;
            audio->idle_rate = ctx.rate;
            audio->idle_bits = ctx.bits;
            audio->idle_period = ctx.period_frames;
            audio->idle_count = ctx.period_count;
        } else if (ctx.pcm)
            pcm_close(ctx.pcm);
    }
    if (!audio->idle_pcm)
        epass_audio_release(&audio->focus_fd);
    atomic_store(&audio->pcm_bits, 0);
    atomic_store(&audio->pcm_rate, 0);
    atomic_store(&audio->ring_fill_pct, 0);
    atomic_store(&audio->state, state);
    atomic_store(&audio->running, false);
    return NULL;
}

void music_audio_init(music_audio_t *audio, play_mode_t initial_mode)
{
    memset(audio, 0, sizeof(*audio));
    audio->focus_fd = -1;
    atomic_init(&audio->vis_enabled, true);
    pthread_mutex_init(&audio->queue_mu, NULL);
    audio->queue_mu_ready = true;
    audio->rng_state = (unsigned)time(NULL) ^ 0xa5a55a5au;
    if ((unsigned)initial_mode >= PLAY_MODE_COUNT)
        initial_mode = PLAY_MODE_NORMAL;
    audio->mode = initial_mode;
    atomic_store(&audio->play_mode, (int)initial_mode);
    atomic_store(&audio->requested_track, MUSIC_NO_TRACK);
    atomic_store(&audio->current_track, MUSIC_NO_TRACK);
    atomic_store(&audio->state, MUSIC_FINISHED);
    audio->priority_next = MUSIC_NO_TRACK;
    audio->vis_ring = calloc((size_t)MUSIC_VIS_RING_FRAMES * MUSIC_CHANNELS, sizeof(int16_t));
    atomic_store(&audio->vis_delay_ms, -1);
    atomic_store(&audio->vis_base_delay_ms, 341u);
    atomic_store(&audio->vis_ui_comp_ms, 16u);
    atomic_store(&audio->vis_auto_delay_ms, 325u);
    atomic_store(&audio->vis_calib_delta_ms, -16);
}

void music_audio_release_device(music_audio_t *audio)
{
    music_audio_stop(audio);
    if (audio->idle_pcm) {
        pcm_close(audio->idle_pcm);
        audio->idle_pcm = NULL;
    }
    if (audio->queue_mu_ready)
        epass_audio_release(&audio->focus_fd);
}

void music_audio_destroy(music_audio_t *audio)
{
    music_audio_release_device(audio);
    free(audio->vis_ring);
    audio->vis_ring = NULL;
    if (audio->queue_mu_ready) {
        pthread_mutex_lock(&audio->queue_mu);
        free_queue_locked(audio);
        pthread_mutex_unlock(&audio->queue_mu);
        pthread_mutex_destroy(&audio->queue_mu);
        audio->queue_mu_ready = false;
    }
}

bool music_audio_play_queue_ex(music_audio_t *audio, char *const *tracks, unsigned count,
                               unsigned index, unsigned seek_ms, bool start_paused)
{
    if (!tracks || index >= count)
        return false;
    if (!audio->queue_mu_ready)
        music_audio_init(audio, PLAY_MODE_NORMAL);

    char **copy = calloc(count, sizeof(*copy));
    unsigned *order = malloc(count * sizeof(*order));
    unsigned *queue_order = malloc(count * sizeof(*queue_order));
    if (!copy || !order || !queue_order) {
        free(copy);
        free(order);
        free(queue_order);
        return false;
    }
    for (unsigned i = 0; i < count; ++i) {
        copy[i] = strdup(tracks[i]);
        if (!copy[i]) {
            for (unsigned j = 0; j < i; ++j)
                free(copy[j]);
            free(copy);
            free(order);
            free(queue_order);
            return false;
        }
        queue_order[i] = i;
    }

    if (!atomic_load(&audio->running) && audio->focus_fd < 0) {
        audio->focus_fd = epass_audio_acquire();
        if (audio->focus_fd < 0) {
            for (unsigned i = 0; i < count; ++i)
                free(copy[i]);
            free(copy);
            free(order);
            free(queue_order);
            atomic_store(&audio->state, MUSIC_AUDIO_BUSY);
            return false;
        }
    }

    pthread_mutex_lock(&audio->queue_mu);
    free_queue_locked(audio);
    ab_clear(audio);
    audio->queue_paths = copy;
    audio->queue_count = count;
    audio->play_order = order;
    audio->queue_order = queue_order;
    audio->pending_seek_ms = seek_ms;
    rebuild_order_locked(audio, index, false);
    atomic_fetch_add(&audio->queue_version, 1);
    unsigned chosen = audio->play_order[audio->order_pos];
    pthread_mutex_unlock(&audio->queue_mu);

    if (audio->active && atomic_load(&audio->running)) {
        atomic_store(&audio->pause, start_paused);
        atomic_store(&audio->requested_track, chosen);
        return true;
    }

    music_audio_stop(audio);
    atomic_store(&audio->stop, false);
    atomic_store(&audio->pause, start_paused);
    atomic_store(&audio->reopen, false);
    atomic_store(&audio->running, true);
    atomic_store(&audio->pcm_bits, 0);
    atomic_store(&audio->writes_ok, 0);
    atomic_store(&audio->writes_epipe, 0);
    atomic_store(&audio->decode_waits, 0);
    atomic_store(&audio->writes_err, 0);
    atomic_store(&audio->partial_writes, 0);
    atomic_store(&audio->recov_count, 0);
    atomic_store(&audio->prestart_ok, 0);
    atomic_store(&audio->last_errno, 0);
    atomic_store(&audio->last_req_frames, 0);
    atomic_store(&audio->last_ack_frames, 0);
    atomic_store(&audio->frames_written, 0);
    atomic_store(&audio->sample_min, 0);
    atomic_store(&audio->sample_max, 0);
    atomic_store(&audio->nonzero_words, 0);
    for (unsigned i = 0; i < 4; ++i)
        atomic_store(&audio->sample_words[i], 0);
    atomic_store(&audio->requested_track, chosen);
    atomic_store(&audio->current_track, chosen);
    atomic_store(&audio->state, MUSIC_LOADING);
    atomic_store(&audio->elapsed, seek_ms / 1000u);
    atomic_store(&audio->elapsed_ms, seek_ms);
    atomic_store(&audio->duration, 0);
    atomic_store(&audio->sample_peak, 0);
    audio->active = pthread_create(&audio->worker, NULL, playback_worker, audio) == 0;
    if (!audio->active) {
        atomic_store(&audio->running, false);
        if (!audio->idle_pcm)
            epass_audio_release(&audio->focus_fd);
        atomic_store(&audio->state, MUSIC_PCM_ERROR);
    }
    return audio->active;
}

bool music_audio_play_queue(music_audio_t *audio, char *const *tracks, unsigned count,
                            unsigned index, unsigned seek_ms)
{
    return music_audio_play_queue_ex(audio, tracks, count, index, seek_ms, false);
}

bool music_audio_enqueue(music_audio_t *audio, const char *path, bool play_next)
{
    if (!audio || !audio->queue_mu_ready || !path || !*path)
        return false;
    char *copy = strdup(path);
    if (!copy)
        return false;
    pthread_mutex_lock(&audio->queue_mu);
    unsigned n = audio->queue_count;
    if (n == UINT_MAX) {
        pthread_mutex_unlock(&audio->queue_mu);
        free(copy);
        return false;
    }
    char **paths = malloc(((size_t)n + 1) * sizeof(*paths));
    unsigned *order = malloc(((size_t)n + 1) * sizeof(*order));
    unsigned *queue_order = malloc(((size_t)n + 1) * sizeof(*queue_order));
    if (!paths || !order || !queue_order) {
        free(paths);
        free(order);
        free(queue_order);
        pthread_mutex_unlock(&audio->queue_mu);
        free(copy);
        return false;
    }
    if (n) {
        memcpy(paths, audio->queue_paths, n * sizeof(*paths));
        memcpy(order, audio->play_order, n * sizeof(*order));
        memcpy(queue_order, audio->queue_order, n * sizeof(*queue_order));
    }
    paths[n] = copy;
    bool active = n && audio->active && atomic_load(&audio->running);
    unsigned insert = active && play_next ? audio->order_pos + 1 : n;
    if (insert > n)
        insert = n;
    memmove(order + insert + 1, order + insert, (n - insert) * sizeof(*order));
    order[insert] = n;
    unsigned base_insert = n;
    if (active && play_next) {
        unsigned current = atomic_load(&audio->current_track);
        for (unsigned i = 0; i < n; ++i)
            if (queue_order[i] == current) {
                base_insert = i + 1;
                break;
            }
    }
    memmove(queue_order + base_insert + 1, queue_order + base_insert,
            (n - base_insert) * sizeof(*queue_order));
    queue_order[base_insert] = n;
    free(audio->queue_paths);
    free(audio->play_order);
    free(audio->queue_order);
    audio->queue_paths = paths;
    audio->play_order = order;
    audio->queue_order = queue_order;
    audio->queue_count = n + 1;
    if (active && play_next)
        audio->priority_next = n;
    atomic_fetch_add(&audio->queue_version, 1);
    pthread_mutex_unlock(&audio->queue_mu);
    return true;
}

static bool trigger_index_locked(music_audio_t *audio, unsigned target)
{
    ab_clear(audio);
    audio->pending_seek_ms = 0;
    if (audio->active && atomic_load(&audio->running)) {
        atomic_store(&audio->pause, false);
        atomic_store(&audio->requested_track, target);
        return true;
    }
    return false;
}

bool music_audio_select_path(music_audio_t *audio,const char *path)
{
    if (!audio || !audio->queue_mu_ready || !path) return false;
    pthread_mutex_lock(&audio->queue_mu);
    bool ok=false;
    for (unsigned i=0;audio->play_order && i<audio->queue_count;i++) {
        unsigned idx=audio->play_order[i];
        if (idx<audio->queue_count && !strcmp(audio->queue_paths[idx],path)) {
            audio->order_pos=i;
            audio->priority_next=MUSIC_NO_TRACK;
            ok=trigger_index_locked(audio,idx);break;
        }
    }
    pthread_mutex_unlock(&audio->queue_mu);
    return ok;
}

bool music_audio_play_order_pos(music_audio_t *audio, unsigned position)
{
    if (!audio || !audio->queue_mu_ready)
        return false;
    pthread_mutex_lock(&audio->queue_mu);
    bool ok = false;
    char **restart = NULL;
    unsigned count = 0;
    if (position < audio->queue_count && audio->play_order) {
        audio->order_pos = position;
        audio->priority_next = MUSIC_NO_TRACK;
        ok = trigger_index_locked(audio, audio->play_order[position]);
        if (!ok) {
            count = audio->queue_count;
            restart = calloc(count, sizeof(*restart));
            if (restart)
                for (unsigned i = 0; i < count; ++i) {
                    restart[i] = strdup(audio->queue_paths[audio->play_order[i]]);
                    if (!restart[i]) {
                        for (unsigned j = 0; j < i; ++j)
                            free(restart[j]);
                        free(restart);
                        restart = NULL;
                        break;
                    }
                }
        }
    }
    pthread_mutex_unlock(&audio->queue_mu);
    if (restart) {
        ok = music_audio_play_queue(audio, restart, count, position, 0);
        for (unsigned i = 0; i < count; ++i)
            free(restart[i]);
        free(restart);
    }
    return ok;
}

bool music_audio_move_order_pos(music_audio_t *audio, unsigned position, int direction)
{
    if (!audio || !audio->queue_mu_ready || (direction != -1 && direction != 1))
        return false;
    pthread_mutex_lock(&audio->queue_mu);
    bool active = audio->active && atomic_load(&audio->running);
    int64_t destination = (int64_t)position + direction;
    bool ok = position < audio->queue_count && destination >= 0 &&
              (uint64_t)destination < audio->queue_count && audio->play_order &&
              audio->queue_order &&
              (!active || (position > audio->order_pos &&
                           (unsigned)destination > audio->order_pos));
    if (ok) {
        unsigned to = (unsigned)destination;
        unsigned a = audio->play_order[position];
        unsigned b = audio->play_order[to];
        audio->play_order[position] = b;
        audio->play_order[to] = a;
        unsigned ai = 0, bi = 0;
        for (unsigned i = 0; i < audio->queue_count; ++i) {
            if (audio->queue_order[i] == a)
                ai = i;
            if (audio->queue_order[i] == b)
                bi = i;
        }
        audio->queue_order[ai] = b;
        audio->queue_order[bi] = a;
        atomic_fetch_add(&audio->queue_version, 1);
    }
    pthread_mutex_unlock(&audio->queue_mu);
    return ok;
}

bool music_audio_remove_order_pos(music_audio_t *audio, unsigned position)
{
    if (!audio || !audio->queue_mu_ready)
        return false;
    pthread_mutex_lock(&audio->queue_mu);
    bool active = audio->active && atomic_load(&audio->running);
    if (position >= audio->queue_count || !audio->play_order || !audio->queue_order ||
        !audio->queue_paths || (active && position <= audio->order_pos)) {
        pthread_mutex_unlock(&audio->queue_mu);
        return false;
    }
    unsigned removed_track = audio->play_order[position];
    unsigned old_count = audio->queue_count;
    free(audio->queue_paths[removed_track]);
    if (removed_track + 1u < old_count) {
        memmove(&audio->queue_paths[removed_track], &audio->queue_paths[removed_track + 1u],
                (old_count - removed_track - 1u) * sizeof(char *));
    }
    if (position + 1u < old_count) {
        memmove(&audio->play_order[position], &audio->play_order[position + 1u],
                (old_count - position - 1u) * sizeof(unsigned));
    }
    unsigned q_pos = old_count;
    for (unsigned i = 0; i < old_count; ++i) {
        if (audio->queue_order[i] == removed_track) {
            q_pos = i;
            break;
        }
    }
    if (q_pos + 1u < old_count) {
        memmove(&audio->queue_order[q_pos], &audio->queue_order[q_pos + 1u],
                (old_count - q_pos - 1u) * sizeof(unsigned));
    }
    unsigned new_count = old_count - 1u;
    for (unsigned i = 0; i < new_count; ++i) {
        if (audio->play_order[i] > removed_track)
            --audio->play_order[i];
        if (audio->queue_order[i] > removed_track)
            --audio->queue_order[i];
    }
    unsigned cur = atomic_load(&audio->current_track);
    if (cur != MUSIC_NO_TRACK && cur > removed_track)
        atomic_store(&audio->current_track, cur - 1u);
    unsigned req = atomic_load(&audio->requested_track);
    if (req != MUSIC_NO_TRACK && req > removed_track)
        atomic_store(&audio->requested_track, req - 1u);
    if (audio->priority_next == removed_track)
        audio->priority_next = MUSIC_NO_TRACK;
    else if (audio->priority_next != MUSIC_NO_TRACK && audio->priority_next > removed_track)
        --audio->priority_next;

    audio->queue_count = new_count;
    atomic_fetch_add(&audio->queue_version, 1);
    pthread_mutex_unlock(&audio->queue_mu);
    return true;
}

void music_audio_clear_queue(music_audio_t *audio)
{
    if (!audio)
        return;
    music_audio_stop(audio);
    if (audio->queue_mu_ready) {
        pthread_mutex_lock(&audio->queue_mu);
        free_queue_locked(audio);
        atomic_fetch_add(&audio->queue_version, 1);
        pthread_mutex_unlock(&audio->queue_mu);
    }
}

bool music_audio_seek(music_audio_t *audio, unsigned seek_ms)
{
    if (!audio->queue_mu_ready || !audio->active || !atomic_load(&audio->running))
        return false;
    pthread_mutex_lock(&audio->queue_mu);
    unsigned cur = atomic_load(&audio->current_track);
    bool ok = false;
    if (cur < audio->queue_count) {
        unsigned end=atomic_load(&audio->ab_end_ms);
        if(end && (seek_ms>=end || seek_ms<atomic_load(&audio->ab_start_plus_one)-1)) ab_clear(audio);
        audio->pending_seek_ms = seek_ms;
        atomic_store(&audio->requested_track, cur);
        ok = true;
    }
    pthread_mutex_unlock(&audio->queue_mu);
    return ok;
}

bool music_audio_next(music_audio_t *audio)
{
    if (!audio->queue_mu_ready)
        return false;
    pthread_mutex_lock(&audio->queue_mu);
    audio->priority_next = MUSIC_NO_TRACK;
    bool ok = false;
    if (audio->queue_count && audio->play_order) {
        unsigned cur = atomic_load(&audio->current_track);
        unsigned target = MUSIC_NO_TRACK;
        if (audio->order_pos + 1 < audio->queue_count) {
            ++audio->order_pos;
            target = audio->play_order[audio->order_pos];
        } else if (audio->mode == PLAY_MODE_SHUFFLE_REPEAT) {
            rebuild_order_locked(audio, cur, true);
            target = audio->play_order[0];
        } else if (audio->mode == PLAY_MODE_REPEAT_ALL || audio->mode == PLAY_MODE_REPEAT_ONE) {
            audio->order_pos = 0;
            target = audio->play_order[0];
        }
        if (target != MUSIC_NO_TRACK)
            ok = trigger_index_locked(audio, target);
    }
    pthread_mutex_unlock(&audio->queue_mu);
    return ok;
}

bool music_audio_prev(music_audio_t *audio)
{
    if (!audio->queue_mu_ready)
        return false;
    pthread_mutex_lock(&audio->queue_mu);
    audio->priority_next = MUSIC_NO_TRACK;
    bool ok = false;
    if (audio->queue_count && audio->play_order) {
        unsigned cur = atomic_load(&audio->current_track);
        unsigned target = MUSIC_NO_TRACK;
        if (atomic_load(&audio->elapsed) > 3 && cur < audio->queue_count) {
            target = cur;
        } else if (audio->order_pos > 0) {
            --audio->order_pos;
            target = audio->play_order[audio->order_pos];
        } else if (audio->mode == PLAY_MODE_REPEAT_ALL || audio->mode == PLAY_MODE_REPEAT_ONE ||
                   audio->mode == PLAY_MODE_SHUFFLE_REPEAT) {
            audio->order_pos = audio->queue_count - 1;
            target = audio->play_order[audio->order_pos];
        } else {
            target = audio->play_order[0];
        }
        if (target != MUSIC_NO_TRACK)
            ok = trigger_index_locked(audio, target);
    }
    pthread_mutex_unlock(&audio->queue_mu);
    return ok;
}

void music_audio_set_mode(music_audio_t *audio, play_mode_t mode)
{
    if ((unsigned)mode >= PLAY_MODE_COUNT)
        mode = PLAY_MODE_NORMAL;
    if (!audio->queue_mu_ready) {
        audio->mode = mode;
        atomic_store(&audio->play_mode, (int)mode);
        return;
    }
    pthread_mutex_lock(&audio->queue_mu);
    bool was_shuffle = is_shuffle_mode(audio->mode);
    bool now_shuffle = is_shuffle_mode(mode);
    audio->mode = mode;
    atomic_store(&audio->play_mode, (int)mode);
    if (audio->queue_count && audio->play_order && was_shuffle != now_shuffle) {
        unsigned cur = atomic_load(&audio->current_track);
        if (cur >= audio->queue_count)
            cur = 0;
        rebuild_order_locked(audio, cur, false);
    }
    pthread_mutex_unlock(&audio->queue_mu);
}

play_mode_t music_audio_cycle_mode(music_audio_t *audio)
{
    play_mode_t next = (play_mode_t)(((unsigned)atomic_load(&audio->play_mode) + 1u) % PLAY_MODE_COUNT);
    music_audio_set_mode(audio, next);
    return next;
}

bool music_audio_current_path(music_audio_t *audio, char *out, size_t size)
{
    if (!out || !size)
        return false;
    out[0] = '\0';
    if (!audio->queue_mu_ready)
        return false;
    pthread_mutex_lock(&audio->queue_mu);
    bool has = audio->active_path[0] != '\0';
    if (has)
        snprintf(out, size, "%s", audio->active_path);
    pthread_mutex_unlock(&audio->queue_mu);
    return has;
}

bool music_audio_vis_copy(const music_audio_t *audio, int16_t *lr_out,
                          unsigned max_frames, unsigned *out_frames, unsigned *out_rate)
{
    if (!audio || !audio->vis_ring || !lr_out || max_frames == 0)
        return false;
    uint32_t w = atomic_load_explicit(&audio->vis_write_pos, memory_order_acquire);
    unsigned r = atomic_load_explicit(&audio->vis_cur_rate, memory_order_relaxed);
    if (w == 0 || r == 0)
        return false;
    int dm = atomic_load_explicit(&audio->vis_delay_ms, memory_order_relaxed);
    unsigned delay_ms = dm < 0 ? atomic_load_explicit(&audio->vis_auto_delay_ms, memory_order_relaxed)
                               : (unsigned)dm;
    unsigned delay_frames = (unsigned)(((uint64_t)delay_ms * r) / 1000ULL);
    if (delay_frames + max_frames > MUSIC_VIS_RING_FRAMES)
        delay_frames = MUSIC_VIS_RING_FRAMES - max_frames;
    if (w <= delay_frames)
        return false;
    uint32_t avail = w - delay_frames;
    unsigned n = avail < max_frames ? (unsigned)avail : max_frames;
    uint32_t start = avail - n;
    const unsigned mask = MUSIC_VIS_RING_FRAMES - 1u;
    for (unsigned i = 0; i < n; ++i) {
        unsigned src_i = (start + i) & mask;
        lr_out[2u * i + 0u] = audio->vis_ring[2u * src_i + 0u];
        lr_out[2u * i + 1u] = audio->vis_ring[2u * src_i + 1u];
    }
    if (out_frames)
        *out_frames = n;
    if (out_rate)
        *out_rate = r;
    return true;
}

bool music_audio_copy_queue(music_audio_t *audio, char ***paths_out, unsigned *count_out,
                            unsigned *index_out)
{
    if (paths_out) *paths_out = NULL;
    if (count_out) *count_out = 0;
    if (index_out) *index_out = 0;
    if (!audio || !audio->queue_mu_ready || !paths_out || !count_out)
        return false;

    pthread_mutex_lock(&audio->queue_mu);
    unsigned count = audio->queue_count;
    if (!count || !audio->queue_paths) {
        pthread_mutex_unlock(&audio->queue_mu);
        return false;
    }
    char **copy = calloc(count, sizeof(*copy));
    if (!copy) {
        pthread_mutex_unlock(&audio->queue_mu);
        return false;
    }
    for (unsigned i = 0; i < count; ++i) {
        unsigned qi = audio->queue_order ? audio->queue_order[i] : i;
        if (qi >= count || !audio->queue_paths[qi])
            continue;
        copy[i] = strdup(audio->queue_paths[qi]);
        if (!copy[i]) {
            for (unsigned j = 0; j < i; ++j)
                free(copy[j]);
            free(copy);
            pthread_mutex_unlock(&audio->queue_mu);
            return false;
        }
    }
    unsigned cur = atomic_load(&audio->current_track);
    unsigned cur_pos = 0;
    if (cur < count && audio->queue_order) {
        for (unsigned i = 0; i < count; ++i) {
            if (audio->queue_order[i] == cur) {
                cur_pos = i;
                break;
            }
        }
    } else if (cur < count) {
        cur_pos = cur;
    }
    pthread_mutex_unlock(&audio->queue_mu);

    *paths_out = copy;
    *count_out = count;
    if (index_out)
        *index_out = cur_pos;
    return true;
}

bool music_audio_reopen(music_audio_t *audio)
{
    if (!audio->active || !audio->queue_mu_ready)
        return false;
    pthread_mutex_lock(&audio->queue_mu);
    if (!audio->queue_count || !audio->queue_paths) {
        pthread_mutex_unlock(&audio->queue_mu);
        return false;
    }
    unsigned index = atomic_load(&audio->current_track);
    if (index >= audio->queue_count)
        index = 0;
    int cur_state = atomic_load(&audio->state);
    unsigned seek_ms = (cur_state == MUSIC_FINISHED || cur_state == MUSIC_BAD_FILE)
                           ? 0u
                           : atomic_load(&audio->elapsed_ms);
    char **copy = calloc(audio->queue_count, sizeof(*copy));
    unsigned count = audio->queue_count;
    bool ok = copy != NULL;
    for (unsigned i = 0; ok && i < count; ++i) {
        copy[i] = strdup(audio->queue_paths[i]);
        if (!copy[i])
            ok = false;
    }
    pthread_mutex_unlock(&audio->queue_mu);
    if (!ok) {
        if (copy) {
            for (unsigned i = 0; i < count; ++i)
                free(copy[i]);
            free(copy);
        }
        return false;
    }
    music_audio_stop(audio);
    bool started = music_audio_play_queue(audio, copy, count, index, seek_ms);
    for (unsigned i = 0; i < count; ++i)
        free(copy[i]);
    free(copy);
    return started;
}

void music_audio_stop(music_audio_t *audio)
{
    ab_clear(audio);
    if (audio->active) {
        atomic_store(&audio->stop, true);
        pthread_join(audio->worker, NULL);
        audio->active = false;
    }
}

int music_audio_probe(const char *path)
{
    decoder_stream_t *ds = calloc(1, sizeof(*ds));
    unsigned rate = MUSIC_RATE;
    unsigned period_frames = MUSIC_PERIOD;
    if (!ds || open_decoder_stream(path, ds, &rate, &period_frames) != MA_SUCCESS) {
        free(ds);
        return 1;
    }
    ma_uint64 total = 0;
    music_block_t block;
    bool ok;
    uint32_t peak = 0;
    while ((ok = decode_block(ds, &block, period_frames)) && block.frames) {
        total += block.frames;
        for (unsigned i = 0; i < block.frames * MUSIC_CHANNELS; ++i) {
            int32_t sample = block.samples[i];
            uint32_t magnitude = sample < 0 ? (uint32_t)(-(int64_t)sample) : (uint32_t)sample;
            if (magnitude > peak)
                peak = magnitude;
        }
    }
    close_decoder_stream(ds);
    free(ds);
    if (!ok || !total)
        return 1;
    printf("%u Hz, %u channels, S32 decode, %llu frames, peak %u\n",
           rate, MUSIC_CHANNELS, (unsigned long long)total, peak);
    return 0;
}

bool music_audio_benchmark(const char *path, unsigned max_seconds,
                           const atomic_bool *cancel, music_decode_benchmark_t *result)
{
    if (!result || !path || !max_seconds)
        return false;
    *result = (music_decode_benchmark_t){0};
    decoder_stream_t *ds = calloc(1, sizeof(*ds));
    if (!ds) {
        result->error = MA_OUT_OF_MEMORY;
        return false;
    }
    uint64_t start = now_us();
    unsigned rate = MUSIC_RATE;
    unsigned period_frames = MUSIC_PERIOD;
    ma_result rc = open_decoder_stream(path, ds, &rate, &period_frames);
    if (rc != MA_SUCCESS) {
        result->error = rc;
        free(ds);
        return false;
    }
    uint64_t max_frames = (uint64_t)max_seconds * rate;
    uint64_t decode_us_total = 0;
    music_block_t block;
    while (result->frames < max_frames &&
           (!cancel || !atomic_load_explicit(cancel, memory_order_relaxed))) {
        uint64_t t0 = now_us();
        bool ok = decode_block(ds, &block, period_frames);
        unsigned us = (unsigned)(now_us() - t0);
        decode_us_total += us;
        if (us > result->max_block_us)
            result->max_block_us = us;
        if (!ok) {
            result->error = MA_ERROR;
            break;
        }
        if (!block.frames)
            break;
        result->frames += block.frames;
    }
    result->wall_ms = (unsigned)((now_us() - start) / 1000u);
    result->decode_ms = (unsigned)(decode_us_total / 1000u);
    close_decoder_stream(ds);
    free(ds);
    return result->error == 0 && result->frames > 0 &&
           (!cancel || !atomic_load_explicit(cancel, memory_order_relaxed));
}
