#include "audio.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "audio_core.h"

#ifndef EMU_AUDIO_WITH_ALSA

emu_audio_t *emu_audio_open(unsigned source_rate)
{
    (void)source_rate;
    return NULL;
}
void emu_audio_close(emu_audio_t *audio) { (void)audio; }
void emu_audio_set_source_rate(emu_audio_t *audio, unsigned source_rate)
{
    (void)audio;
    (void)source_rate;
}
void emu_audio_set_paused(emu_audio_t *audio, bool paused)
{
    (void)audio;
    (void)paused;
}
void emu_audio_push(emu_audio_t *audio, const int16_t *stereo, size_t frames)
{
    (void)audio;
    (void)stereo;
    (void)frames;
}

#else

#include <pthread.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <sound/asound.h>
#include <tinyalsa/asoundlib.h>

#include "epass_audio_focus.h"

struct emu_audio {
    emu_audio_core_t core;
    pthread_mutex_t mutex;
    pthread_cond_t cond;
    struct pcm *pcm;
    int focus_fd;
    pthread_t worker;
    bool worker_started;
    bool stop;
    bool paused;
    bool failed;
};

static int find_card(void)
{
    FILE *cards = fopen("/proc/asound/cards", "r");
    if (!cards)
        return -1;
    int card = -1;
    char line[256];
    while (fgets(line, sizeof(line), cards)) {
        if (strstr(line, "Passport-TAC5242") && sscanf(line, "%d [", &card) == 1)
            break;
        card = -1;
    }
    fclose(cards);
    return card;
}

static struct pcm *open_pcm(unsigned card)
{
    /* Match the proven sonix_music period-count fallback (32 -> 16 -> 8). */
    for (unsigned count = 32; count >= 8; count /= 2) {
        unsigned start = 4 < count ? 4 : count / 2;
        struct pcm_config config = {
            .channels = EMU_AUDIO_CHANNELS,
            .rate = EMU_AUDIO_RATE,
            .period_size = EMU_AUDIO_PERIOD_FRAMES,
            .period_count = count,
            .format = PCM_FORMAT_S16_LE,
            .start_threshold = EMU_AUDIO_PERIOD_FRAMES * start,
            .stop_threshold = EMU_AUDIO_PERIOD_FRAMES * count,
        };
        struct pcm *pcm = pcm_open(card, 0, PCM_OUT, &config);
        if (pcm && pcm_is_ready(pcm))
            return pcm;
        if (pcm)
            pcm_close(pcm);
    }
    return NULL;
}

static int write_block(emu_audio_t *audio, const int16_t *samples)
{
    int fd = pcm_get_file_descriptor(audio->pcm);
    unsigned offset = 0;
    while (offset < EMU_AUDIO_PERIOD_FRAMES) {
        struct snd_xferi transfer = {
            .buf = (void *)(samples + offset * EMU_AUDIO_CHANNELS),
            .frames = EMU_AUDIO_PERIOD_FRAMES - offset,
        };
        if (ioctl(fd, SNDRV_PCM_IOCTL_WRITEI_FRAMES, &transfer) < 0) {
            if (errno == EINTR)
                continue;
            return -errno;
        }
        if (transfer.result <= 0 ||
            (unsigned long)transfer.result >
                (unsigned long)(EMU_AUDIO_PERIOD_FRAMES - offset))
            return -EIO;
        offset += (unsigned)transfer.result;
    }
    return 0;
}

static bool write_with_recovery(emu_audio_t *audio, const int16_t *samples)
{
    for (unsigned tries = 0; tries < 3; ++tries) {
        int error = write_block(audio, samples);
        if (error == 0)
            return true;
        if (error != -EPIPE && error != -EBADFD && error != -ESTRPIPE) {
            fprintf(stderr, "emulator: audio write failed: %s\n",
                    strerror(-error));
            return false;
        }
        if (pcm_prepare(audio->pcm) != 0) {
            fprintf(stderr, "emulator: audio recover failed: %s\n",
                    pcm_get_error(audio->pcm));
            return false;
        }
    }
    return false;
}

static void *audio_worker(void *arg)
{
    emu_audio_t *audio = arg;
    int16_t block[EMU_AUDIO_PERIOD_FRAMES * EMU_AUDIO_CHANNELS];

    bool prepared = false;
    for (unsigned tries = 0; tries < 3 && !prepared; ++tries) {
        if (pcm_prepare(audio->pcm) == 0)
            prepared = true;
        else
            usleep(5000);
    }
    if (!prepared) {
        fprintf(stderr, "emulator: audio prepare failed: %s\n",
                pcm_get_error(audio->pcm));
        pthread_mutex_lock(&audio->mutex);
        audio->failed = true;
        pthread_mutex_unlock(&audio->mutex);
        return NULL;
    }

    for (;;) {
        pthread_mutex_lock(&audio->mutex);
        while (!audio->stop && !audio->paused &&
               emu_audio_core_available(&audio->core) <
                   EMU_AUDIO_PERIOD_FRAMES)
            pthread_cond_wait(&audio->cond, &audio->mutex);
        if (audio->stop) {
            pthread_mutex_unlock(&audio->mutex);
            break;
        }
        if (audio->paused) {
            pthread_mutex_unlock(&audio->mutex);
            memset(block, 0, sizeof(block));
        } else {
            unsigned got = emu_audio_core_read(&audio->core, block,
                                                EMU_AUDIO_PERIOD_FRAMES);
            pthread_mutex_unlock(&audio->mutex);
            if (got < EMU_AUDIO_PERIOD_FRAMES)
                memset(block + got * EMU_AUDIO_CHANNELS, 0,
                       (EMU_AUDIO_PERIOD_FRAMES - got) *
                           EMU_AUDIO_CHANNELS * sizeof(int16_t));
        }
        if (!write_with_recovery(audio, block)) {
            pthread_mutex_lock(&audio->mutex);
            audio->failed = true;
            pthread_mutex_unlock(&audio->mutex);
            return NULL;
        }
    }
    return NULL;
}

emu_audio_t *emu_audio_open(unsigned source_rate)
{
    emu_audio_t *audio = calloc(1, sizeof(*audio));
    if (!audio)
        return NULL;
    audio->focus_fd = -1;
    if (pthread_mutex_init(&audio->mutex, NULL) != 0)
        goto fail;
    if (pthread_cond_init(&audio->cond, NULL) != 0)
        goto fail_mutex;

    int card = find_card();
    if (card < 0)
        goto fail_cond;
    audio->focus_fd = epass_audio_acquire();
    if (audio->focus_fd < 0) {
        fprintf(stderr, "emulator: audio busy (another app holds focus)\n");
        goto fail_cond;
    }
    audio->pcm = open_pcm((unsigned)card);
    if (!audio->pcm) {
        fprintf(stderr, "emulator: cannot open Passport-TAC5242 PCM at 48000\n");
        goto fail_focus;
    }
    emu_audio_core_reset(&audio->core, source_rate);
    audio->paused = true;
    if (pthread_create(&audio->worker, NULL, audio_worker, audio) != 0)
        goto fail_pcm;
    audio->worker_started = true;
    return audio;

fail_pcm:
    pcm_close(audio->pcm);
    audio->pcm = NULL;
fail_focus:
    epass_audio_release(&audio->focus_fd);
fail_cond:
    pthread_cond_destroy(&audio->cond);
fail_mutex:
    pthread_mutex_destroy(&audio->mutex);
fail:
    free(audio);
    return NULL;
}

void emu_audio_close(emu_audio_t *audio)
{
    if (!audio)
        return;
    pthread_mutex_lock(&audio->mutex);
    audio->stop = true;
    pthread_cond_broadcast(&audio->cond);
    pthread_mutex_unlock(&audio->mutex);
    if (audio->worker_started)
        pthread_join(audio->worker, NULL);
    if (audio->pcm)
        pcm_close(audio->pcm);
    epass_audio_release(&audio->focus_fd);
    pthread_cond_destroy(&audio->cond);
    pthread_mutex_destroy(&audio->mutex);
    free(audio);
}

void emu_audio_set_source_rate(emu_audio_t *audio, unsigned source_rate)
{
    if (!audio)
        return;
    pthread_mutex_lock(&audio->mutex);
    emu_audio_core_reset(&audio->core, source_rate);
    pthread_cond_broadcast(&audio->cond);
    pthread_mutex_unlock(&audio->mutex);
}

void emu_audio_set_paused(emu_audio_t *audio, bool paused)
{
    if (!audio)
        return;
    pthread_mutex_lock(&audio->mutex);
    if (paused) {
        audio->paused = true;
        emu_audio_core_reset(&audio->core, audio->core.resampler.source_rate);
    } else {
        audio->paused = false;
    }
    pthread_cond_broadcast(&audio->cond);
    pthread_mutex_unlock(&audio->mutex);
}

void emu_audio_push(emu_audio_t *audio, const int16_t *stereo, size_t frames)
{
    if (!audio || !stereo || !frames)
        return;
    pthread_mutex_lock(&audio->mutex);
    if (!audio->paused && !audio->failed) {
        emu_audio_core_push(&audio->core, stereo, frames);
        pthread_cond_signal(&audio->cond);
    }
    pthread_mutex_unlock(&audio->mutex);
}

#endif
