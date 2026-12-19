#define _POSIX_C_SOURCE 200809L
#define _FILE_OFFSET_BITS 64
#include "audio.h"
#include "gain.h"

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
    FADE_FRAMES = 1024,      /* 21.3 ms click-free fade for snappy pause/resume */
    PCM_PERIOD_COUNT = 20,   /* 10240 frames = 213.3 ms @ 48 kHz (80 KB S24_LE) */
    START_PERIODS = 8,       /* 4096 frames = 85.3 ms prefill before DMA starts */
    EPIPE_PAD_PERIODS = 4,   /* 42.7 ms silence cushion before refilling real audio */
    DECODE_RING_BLOCKS = 128,/* 65536 frames = 1.365 s decoded PCM ahead in RAM */
    DECODE_LOW_WATER = 80,   /* Wake decoder in ~0.5 s bursts instead of 94x/sec */
    PREFILL_BLOCKS = 32,     /* 341 ms pre-decoded before triggering DMA */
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
    bool dma_started;
    bool need_reopen;
    uint32_t epipe_win_ms;
    unsigned epipe_win_count;
} playback_ctx_t;

typedef struct {
    int32_t samples[MUSIC_PERIOD * MUSIC_CHANNELS];
    unsigned frames;
} music_block_t;

typedef struct {
    FILE *file;
    char io_buf[IO_BUF_BYTES];
    ma_decoder decoder;
} decoder_stream_t;

typedef struct {
    pthread_mutex_t mu;
    pthread_cond_t can_read;
    pthread_cond_t can_write;
    music_block_t slots[DECODE_RING_BLOCKS];
    unsigned head, tail, count;
    bool done, decoded_ok, open_failed, abort;
    const char *path;
    music_audio_t *audio;
    pthread_t thread;
    bool thread_active;
} decode_ring_t;

static uint32_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)((uint64_t)ts.tv_sec * 1000u + (uint64_t)(ts.tv_nsec / 1000000L));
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

static ma_result open_decoder_stream(const char *path, decoder_stream_t *s)
{
    memset(&s->decoder, 0, sizeof(s->decoder));
    s->file = fopen(path, "rb");
    if (!s->file)
        return MA_DOES_NOT_EXIST;
    setvbuf(s->file, s->io_buf, _IOFBF, sizeof(s->io_buf));
    ma_decoder_config config = ma_decoder_config_init(ma_format_s32, MUSIC_CHANNELS, MUSIC_RATE);
    ma_result rc = ma_decoder_init(stream_on_read, stream_on_seek, s, &config, &s->decoder);
    if (rc != MA_SUCCESS) {
        fclose(s->file);
        s->file = NULL;
    }
    return rc;
}

static void close_decoder_stream(decoder_stream_t *s)
{
    ma_decoder_uninit(&s->decoder);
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

static struct pcm *open_playback(music_audio_t *audio, unsigned card, unsigned *bits)
{
    struct pcm_config config = {
        .channels = MUSIC_CHANNELS, .rate = MUSIC_RATE, .format = PCM_FORMAT_S24_LE,
        .period_size = MUSIC_PERIOD, .period_count = PCM_PERIOD_COUNT,
        .start_threshold = MUSIC_PERIOD * START_PERIODS,
        .stop_threshold = MUSIC_PERIOD * PCM_PERIOD_COUNT,
    };
    struct pcm *pcm = NULL;
    audio->open24_err[0] = '\0';
    audio->open16_err[0] = '\0';
    atomic_store(&audio->open24_rc, 0);
    atomic_store(&audio->open16_rc, 0);

    if (!atomic_load(&audio->force_16bit)) {
        pcm = pcm_open(card, 0, PCM_OUT, &config);
        if (pcm && pcm_is_ready(pcm)) {
            atomic_store(&audio->open24_rc, 1);
            *bits = 24;
            return pcm;
        }
        atomic_store(&audio->open24_rc, -1);
        snprintf(audio->open24_err, sizeof(audio->open24_err), "%s",
                 pcm ? pcm_get_error(pcm) : "pcm_open NULL");
        if (pcm)
            pcm_close(pcm);
    } else {
        snprintf(audio->open24_err, sizeof(audio->open24_err), "forced 16-bit");
    }

    config.format = PCM_FORMAT_S16_LE;
    pcm = pcm_open(card, 0, PCM_OUT, &config);
    if (pcm && pcm_is_ready(pcm)) {
        atomic_store(&audio->open16_rc, 1);
        *bits = 16;
        return pcm;
    }
    atomic_store(&audio->open16_rc, -1);
    snprintf(audio->open16_err, sizeof(audio->open16_err), "%s",
             pcm ? pcm_get_error(pcm) : "pcm_open NULL");
    fprintf(stderr, "music_player: %s\n", pcm ? pcm_get_error(pcm) : "PCM open failed");
    if (pcm)
        pcm_close(pcm);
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
                              unsigned periods, int *out_errno)
{
    static const int32_t silence[MUSIC_PERIOD * MUSIC_CHANNELS];
    int fd = pcm_get_file_descriptor(pcm);
    for (unsigned i = 0; i < periods; ++i) {
        const uint8_t *p = (const uint8_t *)silence;
        unsigned rem = MUSIC_PERIOD;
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
    for (unsigned attempt = 0; attempt < MAX_OPEN_FAILS; ++attempt) {
        if (ctx->pcm) {
            pcm_close(ctx->pcm);
            ctx->pcm = NULL;
        }
        sleep_ms(20u * (attempt + 1u));
        if (atomic_load(&audio->stop))
            return false;

        unsigned bits = 0;
        ctx->pcm = open_playback(audio, ctx->card, &bits);
        if (ctx->pcm && prepare_pcm(ctx->pcm) == 0) {
            ctx->bits = bits;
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
                if (write_silence_raw(audio, ctx->pcm, ctx->bits, EPIPE_PAD_PERIODS, &s_err))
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
    static const int32_t silence[MUSIC_PERIOD * MUSIC_CHANNELS];
    for (unsigned i = 0; i < periods; ++i) {
        if (!write_pcm(audio, ctx, silence, MUSIC_PERIOD, false))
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

static bool decode_block(ma_decoder *decoder, music_block_t *block)
{
    ma_uint64 frames = 0;
    ma_result result = ma_decoder_read_pcm_frames(decoder, block->samples, MUSIC_PERIOD, &frames);
    bool ok = result == MA_SUCCESS || result == MA_AT_END;
    block->frames = ok ? (unsigned)frames : 0;
    return ok;
}

static unsigned track_duration(const char *path, ma_decoder *decoder)
{
    const char *ext = strrchr(path, '.');
    ma_uint64 frames = 0;
    /* WAV and FLAC lengths come from headers. MP3 may require a full file scan. */
    if (ext && (!strcasecmp(ext, ".wav") || !strcasecmp(ext, ".flac")) &&
        ma_decoder_get_length_in_pcm_frames(decoder, &frames) == MA_SUCCESS)
        return (unsigned)((frames + MUSIC_RATE - 1) / MUSIC_RATE);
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
    pthread_cond_destroy(&ring->can_read);
    pthread_cond_destroy(&ring->can_write);
    pthread_mutex_destroy(&ring->mu);
}

static void *decode_worker(void *data)
{
    decode_ring_t *ring = data;
    decoder_stream_t *ds = calloc(1, sizeof(*ds));
    if (!ds || open_decoder_stream(ring->path, ds) != MA_SUCCESS) {
        if (ds)
            free(ds);
        pthread_mutex_lock(&ring->mu);
        ring->open_failed = true;
        ring->done = true;
        pthread_cond_broadcast(&ring->can_read);
        pthread_mutex_unlock(&ring->mu);
        return NULL;
    }

    atomic_store(&ring->audio->duration, track_duration(ring->path, &ds->decoder));
    music_block_t blk;
    for (;;) {
        bool ok = decode_block(&ds->decoder, &blk);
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

static bool ring_start_track(decode_ring_t *ring, music_audio_t *audio, const char *path)
{
    ring->head = 0;
    ring->tail = 0;
    ring->count = 0;
    ring->done = false;
    ring->decoded_ok = true;
    ring->open_failed = false;
    ring->abort = false;
    ring->path = path;
    ring->audio = audio;
    ring->thread_active = pthread_create(&ring->thread, NULL, decode_worker, ring) == 0;
    return ring->thread_active;
}

static void ring_stop_track(decode_ring_t *ring)
{
    if (!ring->thread_active)
        return;
    pthread_mutex_lock(&ring->mu);
    ring->abort = true;
    pthread_cond_broadcast(&ring->can_write);
    pthread_cond_broadcast(&ring->can_read);
    pthread_mutex_unlock(&ring->mu);
    pthread_join(ring->thread, NULL);
    ring->thread_active = false;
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
        pthread_cond_wait(&ring->can_read, &ring->mu);
    if (ring->count == 0) {
        out->frames = 0;
        *decoded_ok = ring->decoded_ok;
        pthread_mutex_unlock(&ring->mu);
        return false;
    }
    *out = ring->slots[ring->tail];
    ring->tail = (ring->tail + 1u) % DECODE_RING_BLOCKS;
    --ring->count;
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
    /* Map S32 pre-gain level with soft compression into 0..100 for responsive visual bars. */
    unsigned scaled = (unsigned)((uint64_t)peak >> 23); /* 0..256 */
    if (scaled > 100)
        scaled = 100;
    unsigned prev = atomic_load(&audio->sample_peak);
    unsigned smooth = scaled >= prev ? scaled : (prev * 3u + scaled) / 4u;
    atomic_store(&audio->sample_peak, smooth);
}

static playback_state_t stream_track(music_audio_t *audio, decode_ring_t *ring,
                                     playback_ctx_t *ctx, unsigned *pending)
{
    union {
        int32_t words[MUSIC_PERIOD * MUSIC_CHANNELS];
        int16_t halfwords[MUSIC_PERIOD * MUSIC_CHANNELS];
    } output;
    if (!ring_wait_prefill(ring, audio, pending))
        return MUSIC_BAD_FILE;
    if (*pending != MUSIC_NO_TRACK || atomic_load(&audio->stop))
        return MUSIC_FINISHED;

    bool decoded_ok = true;
    music_block_t current, next;
    if (!ring_pop_block(ring, &current, &decoded_ok) || !current.frames)
        return MUSIC_BAD_FILE;
    ring_pop_block(ring, &next, &decoded_ok);

    if (!ctx->dma_started && prepare_pcm(ctx->pcm) != 0 && !recover_pcm(audio, ctx))
        return MUSIC_PCM_ERROR;

    ma_uint64 total = 0;
    music_gain_t gain = {0};
    unsigned volume = UINT_MAX;
    int32_t volume_gain = 0;
    unsigned tone_phase = 0;
    int32_t tone_buf[MUSIC_PERIOD * MUSIC_CHANNELS];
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
        if (requested_volume != volume) {
            volume = requested_volume;
            volume_gain = music_volume_gain(volume);
        }
        bool tone_active = atomic_load(&audio->test_tone);
        unsigned frames = tone_active ? MUSIC_PERIOD : current.frames;
        const int32_t *src = current.samples;
        if (tone_active) {
            fill_test_tone(tone_buf, frames, &tone_phase);
            src = tone_buf;
        }
        update_sample_peak(audio, src, frames);
        bool last = !tone_active && next.frames == 0;
        unsigned lead = 0;
        unsigned bits = ctx->bits;
        void *samples = bits == 24 ? (void *)output.words : (void *)output.halfwords;
        if (last && !stop && !pause && !switching && gain.current == 0 && frames >= 2) {
            lead = frames / 2;
            music_gain_target(&gain, volume_gain, lead);
            music_gain_apply(&gain, src, samples, lead, bits);
        }
        bool tail = last || (!tone_active && next.frames < MUSIC_PERIOD && gain.current != 0);
        unsigned ramp_frames = tail ? frames - lead + next.frames : FADE_FRAMES;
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

        total += frames;
        atomic_store(&audio->elapsed_ms, (unsigned)((total * 1000ULL) / MUSIC_RATE));
        atomic_store(&audio->elapsed, (unsigned)(total / MUSIC_RATE));
        atomic_store(&audio->state, switching ? MUSIC_SWITCHING : MUSIC_PLAYING);
        if (last)
            break;

        if (!tone_active) {
            current = next;
            ring_pop_block(ring, &next, &decoded_ok);
        }
    }
    return decoded_ok || *pending != MUSIC_NO_TRACK || atomic_load(&audio->stop)
               ? MUSIC_FINISHED : MUSIC_BAD_FILE;
}

static playback_state_t run_playlist(music_audio_t *audio, playback_ctx_t *ctx)
{
    decode_ring_t *ring = calloc(1, sizeof(*ring));
    if (!ring || !ring_init(ring)) {
        free(ring);
        return MUSIC_PCM_ERROR;
    }
    if (prepare_pcm(ctx->pcm) != 0) {
        ring_destroy(ring);
        free(ring);
        return MUSIC_PCM_ERROR;
    }
    ctx->dma_started = false;
    atomic_store(&audio->pcm_bits, ctx->bits);
    atomic_store(&audio->prestart_ok, 1);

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
        atomic_store(&audio->current_track, index);
        atomic_store(&audio->elapsed, 0);
        atomic_store(&audio->elapsed_ms, 0);
        atomic_store(&audio->duration, 0);
        atomic_store(&audio->sample_peak, 0);
        atomic_store(&audio->state, MUSIC_LOADING);

        if (!ring_start_track(ring, audio, audio->tracks[index])) {
            atomic_store(&audio->state, MUSIC_BAD_FILE);
            continue;
        }
        playback_state_t state = stream_track(audio, ring, ctx, &pending);
        ring_stop_track(ring);
        if (state == MUSIC_PCM_ERROR) {
            ring_destroy(ring);
            free(ring);
            return state;
        }
        if (atomic_load(&audio->stop))
            break;
        if (pending == MUSIC_NO_TRACK && state == MUSIC_FINISHED && index + 1 < audio->track_count)
            pending = index + 1;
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
    int card = music_codec_card();
    if (card >= 0 && !atomic_load(&audio->stop)) {
        playback_ctx_t ctx = {.card = (unsigned)card};
        ctx.pcm = open_playback(audio, ctx.card, &ctx.bits);
        state = MUSIC_PCM_ERROR;
        if (ctx.pcm) {
            state = run_playlist(audio, &ctx);
            if (ctx.pcm)
                pcm_close(ctx.pcm);
        }
    }
    atomic_store(&audio->pcm_bits, 0);
    atomic_store(&audio->running, false);
    atomic_store(&audio->state, state);
    return NULL;
}

bool music_audio_play(music_audio_t *audio, char *const *tracks, unsigned count, unsigned index)
{
    if (index >= count)
        return false;
    if (audio->active && atomic_load(&audio->running)) {
        atomic_store(&audio->pause, false);
        atomic_store(&audio->requested_track, index);
        return true;
    }
    music_audio_stop(audio);
    audio->tracks = tracks;
    audio->track_count = count;
    atomic_store(&audio->stop, false);
    atomic_store(&audio->pause, false);
    atomic_store(&audio->reopen, false);
    atomic_store(&audio->running, true);
    atomic_store(&audio->pcm_bits, 0);
    atomic_store(&audio->writes_ok, 0);
    atomic_store(&audio->writes_epipe, 0);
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
    atomic_store(&audio->requested_track, index);
    atomic_store(&audio->current_track, index);
    atomic_store(&audio->state, MUSIC_LOADING);
    atomic_store(&audio->elapsed, 0);
    atomic_store(&audio->elapsed_ms, 0);
    atomic_store(&audio->duration, 0);
    atomic_store(&audio->sample_peak, 0);
    audio->active = pthread_create(&audio->worker, NULL, playback_worker, audio) == 0;
    if (!audio->active) {
        atomic_store(&audio->running, false);
        atomic_store(&audio->state, MUSIC_PCM_ERROR);
    }
    return audio->active;
}

bool music_audio_reopen(music_audio_t *audio)
{
    if (!audio->active)
        return false;
    unsigned index = atomic_load(&audio->current_track);
    if (index >= audio->track_count)
        index = 0;
    music_audio_stop(audio);
    return audio->track_count ? music_audio_play(audio, audio->tracks, audio->track_count, index) : false;
}

void music_audio_stop(music_audio_t *audio)
{
    if (audio->active) {
        atomic_store(&audio->stop, true);
        pthread_join(audio->worker, NULL);
        audio->active = false;
    }
}

int music_audio_probe(const char *path)
{
    decoder_stream_t *ds = calloc(1, sizeof(*ds));
    if (!ds || open_decoder_stream(path, ds) != MA_SUCCESS) {
        free(ds);
        return 1;
    }
    ma_uint64 total = 0;
    music_block_t block;
    bool ok;
    uint32_t peak = 0;
    while ((ok = decode_block(&ds->decoder, &block)) && block.frames) {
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
           MUSIC_RATE, MUSIC_CHANNELS, (unsigned long long)total, peak);
    return 0;
}
