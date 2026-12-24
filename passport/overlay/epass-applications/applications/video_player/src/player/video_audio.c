#include "video_audio.h"
#include "../../../common/epass_storage/epass_audio_focus.h"

#include "aac_m4a.h"
#include "gain.h"
#include "utils/log.h"

#include <sound/asound.h>
#include <tinyalsa/asoundlib.h>
#include <limits.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

enum { RATE = 48000, BLOCK = 512 };
#define HOLD UINT_MAX

struct vp_audio {
    FILE *file;
    aac_m4a_t decoder;
    struct pcm *pcm;
    int focus_fd;
    pthread_t worker;
    bool repeat, reusable;
    atomic_int *paused;
    atomic_uint *volume;
    atomic_bool stop, valid;
    atomic_uint anchor, revision, clock_ms;
};

/* The foreground player opens/closes sessions serially. Looping wallpapers
 * never participate, so switching to a different app releases the device. */
static bool retain_output;
static struct pcm *idle_output;
static int idle_focus = -1;
void vp_audio_set_session(bool enabled)
{
    retain_output = enabled;
    if (!enabled && idle_output) {
        pcm_close(idle_output);
        idle_output = NULL;
        epass_audio_release(&idle_focus);
    }
}

static struct pcm *open_output(void)
{
    FILE *cards = fopen("/proc/asound/cards", "r");
    if (!cards)
        return NULL;
    int card = -1;
    char line[160];
    while (fgets(line, sizeof(line), cards)) {
        if (strstr(line, "Passport-TAC5242") && sscanf(line, "%d [", &card) == 1)
            break;
    }
    fclose(cards);
    if (card < 0)
        return NULL;

    const struct pcm_config config = {
        .channels = 2, .rate = RATE, .period_size = BLOCK, .period_count = 8,
        .format = PCM_FORMAT_S16_LE, .start_threshold = BLOCK * 2,
        .stop_threshold = BLOCK * 8,
    };
    struct pcm *pcm = pcm_open((unsigned)card, 0, PCM_OUT, &config);
    if (pcm && pcm_is_ready(pcm))
        return pcm;
    if (pcm)
        pcm_close(pcm);
    return NULL;
}

static bool seek_decoder(vp_audio_t *audio, uint64_t sample)
{
    aac_m4a_t *dec = &audio->decoder;
    if (audio->repeat && dec->total_samples > dec->media_start_sample)
        sample %= dec->total_samples - dec->media_start_sample;
    sample += dec->media_start_sample;
    if (sample >= dec->total_samples)
        return false;
    /* FAAD suppresses its first frame after reset. Feed the preceding AU to
     * restore AAC overlap, then discard the sub-frame offset from the target. */
    uint64_t base = sample / 1024 * 1024;
    if (!aac_m4a_seek_frame(dec, base >= 1024 ? base - 1024 : 0))
        return false;
    unsigned discard = (unsigned)(sample - base);
    if (!base)
        return true; /* first AU after reset is priming */
    int32_t scratch[1024 * 2];
    return !discard || aac_m4a_read_s32(dec, scratch, discard) == discard;
}

/* Several periods of silence can stay queued while paused, but cap the lead
 * to three periods so old audio cannot follow a seek for a noticeable time. */
enum { PCM_LEAD = BLOCK * 3, WARMUP_BLOCKS = 2, RAMP_FRAMES = RATE / 100 };

static void read_block(vp_audio_t *audio, int32_t *samples, bool *has_samples)
{
    unsigned got = *has_samples ? aac_m4a_read_s32(&audio->decoder, samples, BLOCK) : 0;
    if (got < BLOCK && audio->repeat && *has_samples && seek_decoder(audio, 0))
        got += aac_m4a_read_s32(&audio->decoder, samples + got * 2, BLOCK - got);
    if (got < BLOCK) {
        memset(samples + got * 2, 0, (BLOCK - got) * 2 * sizeof(*samples));
        *has_samples = false;
    }
}

static bool write_block(int fd, int16_t *samples)
{
    unsigned offset = 0;
    while (offset < BLOCK) {
        struct snd_xferi transfer = { .buf = samples + offset * 2, .frames = BLOCK - offset };
        if (ioctl(fd, SNDRV_PCM_IOCTL_WRITEI_FRAMES, &transfer) < 0 ||
            transfer.result <= 0 || (unsigned)transfer.result > BLOCK - offset)
            return false;
        offset += (unsigned)transfer.result;
    }
    return true;
}

static void *audio_worker(void *arg)
{
    vp_audio_t *audio = arg;
    unsigned revision = 0, recoveries = 0, failures = 0;
    uint64_t cursor = 0, written = 0, segment_frame = 0, segment_sample = 0;
    bool prepared = false, playing = false, has_samples = false;
    unsigned silence = WARMUP_BLOCKS;
    music_gain_t gain = {0};
    unsigned volume = UINT_MAX;
    int32_t level = 0;
    int fd = pcm_get_file_descriptor(audio->pcm);
    int32_t decoded[BLOCK * 2];
    int16_t output[BLOCK * 2];

    for (;;) {
        bool stop = atomic_load(&audio->stop);
        if (stop && !playing)
            break;
        if (!prepared) {
            if (pcm_prepare(audio->pcm) != 0) {
                if (++failures == 8)
                    break;
                usleep(4000);
                continue;
            }
            prepared = true;
        }

        unsigned current = atomic_load(&audio->revision);
        unsigned anchor = atomic_load(&audio->anchor);
        bool wanted = !stop && anchor != HOLD && !atomic_load(audio->paused);
        bool fading_out = playing && (!wanted || current != revision);
        if (fading_out) {
            /* Finish with the next samples of the old stream, ramped down.
             * Keep DMA and I2S running through the transition and through pause. */
            read_block(audio, decoded, &has_samples);
            music_gain_target(&gain, 0, RAMP_FRAMES);
            music_gain_apply(&gain, decoded, output, BLOCK, 16);
            playing = false;
            silence = 1;
            atomic_store(&audio->valid, false);
        } else {
            if (current != revision) {
                revision = current;
                cursor = anchor == HOLD ? 0 : (uint64_t)anchor * RATE / 1000;
            }
            if (wanted && !playing && !silence) {
                has_samples = seek_decoder(audio, cursor);
                segment_frame = written;
                segment_sample = cursor;
                gain = (music_gain_t){0};
                playing = true;
            }
            if (playing) {
                read_block(audio, decoded, &has_samples);
                unsigned requested_volume = atomic_load(audio->volume);
                if (requested_volume != volume) {
                    volume = requested_volume;
                    level = music_volume_gain(volume);
                }
                music_gain_target(&gain, level, RAMP_FRAMES);
                music_gain_apply(&gain, decoded, output, BLOCK, 16);
            } else {
                memset(output, 0, sizeof(output));
                if (silence)
                    --silence;
            }
        }

        if (!write_block(fd, output)) {
            ++recoveries;
            pcm_stop(audio->pcm);
            prepared = playing = false;
            silence = WARMUP_BLOCKS;
            written = 0;
            atomic_store(&audio->valid, false);
            if (++failures == 8)
                break;
            usleep(2000);
            continue;
        }

        failures = 0;
        written += BLOCK;
        if (playing || fading_out)
            cursor += BLOCK;
        snd_pcm_sframes_t delay;
        while (ioctl(fd, SNDRV_PCM_IOCTL_DELAY, &delay) == 0 && delay >= 0) {
            if (playing && (uint64_t)delay <= written && written - delay >= segment_frame &&
                atomic_load(&audio->revision) == revision && !atomic_load(audio->paused)) {
                uint64_t heard = segment_sample + written - delay - segment_frame;
                atomic_store(&audio->clock_ms, (uint32_t)(heard * 1000 / RATE));
                atomic_store(&audio->valid, true);
            }
            if (delay < PCM_LEAD || atomic_load(&audio->stop))
                break;
            usleep(2000);
        }
    }
    if (prepared) {
        /* Let the last ramp/silence reach the DAC before releasing the device. */
        if (write_block(fd, (int16_t[BLOCK * 2]){0}))
            ioctl(fd, SNDRV_PCM_IOCTL_DRAIN);
        audio->reusable = pcm_stop(audio->pcm) == 0 && failures == 0;
    }
    atomic_store(&audio->valid, false);
    log_info("video audio: write recoveries=%u", recoveries);
    return NULL;
}

static vp_audio_t *open_audio(const char *path, atomic_int *paused, atomic_uint *volume, bool repeat)
{
    vp_audio_t *audio = calloc(1, sizeof(*audio));
    if (!audio)
        return NULL;
    audio->focus_fd = -1;
    audio->file = fopen(path, "rb");
    unsigned rate = 0;
    if (!audio->file || !aac_m4a_open(&audio->decoder, audio->file, true, &rate))
        goto fail;
    if (rate == RATE) {
        if (!repeat && retain_output && idle_output) {
            audio->pcm = idle_output;
            idle_output = NULL;
            audio->focus_fd = idle_focus;
            idle_focus = -1;
        } else {
            audio->focus_fd = epass_audio_acquire();
            if (audio->focus_fd >= 0)
                audio->pcm = open_output();
        }
    }
    if (!audio->pcm) {
        log_warn("video audio unavailable (AAC rate %u Hz or no PCM output)", rate);
        goto fail;
    }
    audio->repeat = repeat;
    audio->paused = paused;
    audio->volume = volume;
    atomic_init(&audio->stop, false);
    atomic_init(&audio->valid, false);
    atomic_init(&audio->anchor, HOLD);
    atomic_init(&audio->revision, 0);
    atomic_init(&audio->clock_ms, 0);
    if (pthread_create(&audio->worker, NULL, audio_worker, audio) != 0)
        goto fail;
    return audio;

fail:
    if (audio->pcm)
        pcm_close(audio->pcm);
    epass_audio_release(&audio->focus_fd);
    aac_m4a_close(&audio->decoder);
    if (audio->file)
        fclose(audio->file);
    free(audio);
    return NULL;
}

vp_audio_t *vp_audio_open(const char *path, atomic_int *paused, atomic_uint *volume)
{
    return open_audio(path, paused, volume, false);
}

vp_audio_t *vp_audio_open_loop(const char *path, atomic_int *paused, atomic_uint *volume)
{
    return open_audio(path, paused, volume, true);
}

void vp_audio_close(vp_audio_t *audio)
{
    if (!audio)
        return;
    atomic_store(&audio->stop, true);
    pthread_join(audio->worker, NULL);
    if (retain_output && !audio->repeat && audio->reusable && !idle_output) {
        idle_output = audio->pcm;
        idle_focus = audio->focus_fd;
        audio->focus_fd = -1;
    } else {
        pcm_close(audio->pcm);
        epass_audio_release(&audio->focus_fd);
    }
    aac_m4a_close(&audio->decoder);
    fclose(audio->file);
    free(audio);
}

void vp_audio_anchor(vp_audio_t *audio, uint32_t video_ms)
{
    if (!audio)
        return;
    atomic_store(&audio->valid, false);
    atomic_store(&audio->anchor, video_ms);
    atomic_fetch_add(&audio->revision, 1);
}

void vp_audio_hold(vp_audio_t *audio)
{
    vp_audio_anchor(audio, HOLD);
}

bool vp_audio_clock(vp_audio_t *audio, uint32_t *ms)
{
    if (!audio || !atomic_load(&audio->valid) || atomic_load(audio->paused) ||
        atomic_load(&audio->anchor) == HOLD)
        return false;
    *ms = atomic_load(&audio->clock_ms);
    return true;
}
