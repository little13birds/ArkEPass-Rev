#include "recorder.h"
#include "epass_audio_focus.h"
#include "epass_storage.h"
#include "audio.h"
#include <tinyalsa/asoundlib.h>
#include <math.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

const int rates[] = {48000, 44100, 32000, 16000};
const int minutes[] = {0, 5, 15, 30, 60};
const int seconds[] = {0, 15, 30, 60};
const int cutoffs[] = {0, 80, 120, 180};
const int counts[] = {4, 4, 37, 3, 4, 3, 2, 5, 4, 4, 4, 4};
const Settings presets[] = {{{0, 0, 12, 0, 0, 0, 0, 0, 2, 0, 0}},
                            {{1, 0, 12, 0, 1, 1, 1, 0, 2, 0, 0}},
                            {{2, 3, 12, 0, 2, 2, 1, 0, 2, 0, 0}}};
atomic_int gain_db, volume = 10, seek_seconds;
atomic_bool paused;
static atomic_bool stop, discard, failed, promote;
static atomic_int marker_seek_ms = -1;
static unsigned marks[128], mark_count;
static bool lost_marks;
static pthread_t worker;
static bool active;
static Settings config;
static Operation operation;
static Meter meter;
static Clip source;
static music_audio_t player;
static bool listening, player_ready;
/* Owned by the UI except between pthread_create and pthread_join. */
static struct pcm *input_pcm;
static unsigned input_rate;

/* Only the UI thread owns player lifetime and samples playback state. */
static Meter playback_meter(void)
{
    player.volume = volume;
    player.pause = paused;
    int seek = atomic_exchange(&seek_seconds, 0);
    int jump = atomic_exchange(&marker_seek_ms, -1);
    if (seek || jump >= 0) {
        int64_t target = jump >= 0 ? jump : (int64_t)player.elapsed_ms + 1000LL * seek;
        unsigned end = (uint64_t)source.samples * 1000 / source.rate;
        if (target < 0)
            target = 0;
        if (target >= end)
            target = end ? end - 1 : 0;
        music_audio_seek(&player, (unsigned)target);
    }
    unsigned ms = player.elapsed_ms;
    unsigned bars = ms / 20;
    if (bars < meter.bars || bars - meter.bars > 128) {
        memset(meter.wave, 0, sizeof meter.wave);
        meter.bars = bars;
    }
    while (meter.bars < bars)
        meter.wave[meter.bars++ % 128] = player.sample_peak;
    meter.samples = (uint64_t)ms * source.rate / 1000;
    /* The shared worker stays alive while waiting for another queue item. */
    playback_state_t state = player.state;
    if (state == MUSIC_FINISHED || state == MUSIC_BAD_FILE || state == MUSIC_PCM_ERROR ||
        state == MUSIC_NO_CARD) {
        meter.done = true;
        switch (state) {
        case MUSIC_FINISHED:
            break;
        case MUSIC_NO_CARD:
            meter.error = "未找到声卡";
            break;
        case MUSIC_BAD_FILE:
            meter.error = "无法解码录音";
            break;
        default:
            meter.error = "试听设备异常";
            break;
        }
    }
    return meter;
}
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t available = PTHREAD_COND_INITIALIZER;

enum { BLOCK = 512, CAPACITY = 524288 };
static int16_t ring[CAPACITY];
static unsigned head, tail;
static bool input_done;

Meter snapshot(void)
{
    if (listening)
        return playback_meter();
    pthread_mutex_lock(&lock);
    Meter copy = meter;
    pthread_mutex_unlock(&lock);
    return copy;
}

static char err_copy[96];
static void fail(const char *message)
{
    pthread_mutex_lock(&lock);
    if (!meter.error) {
        snprintf(err_copy, sizeof err_copy, "%s", message ? message : "录音错误");
        meter.error = err_copy;
    }
    pthread_mutex_unlock(&lock);
    failed = true;
}

static int capture_focus = -1;

static struct pcm *open_capture(unsigned rate)
{
    capture_focus = epass_audio_acquire();
    if (capture_focus < 0)
        return NULL;
    int card = music_codec_card();
    if (card < 0) {
        epass_audio_release(&capture_focus);
        return NULL;
    }
    for (unsigned count = 8; count >= 4; count /= 2) {
        struct pcm_config cfg = {.channels = 2,
                                 .rate = rate,
                                 .format = PCM_FORMAT_S16_LE,
                                 .period_size = BLOCK,
                                 .period_count = count,
                                 .start_threshold = 1,
                                 .stop_threshold = BLOCK * count};
        struct pcm *p = pcm_open(card, 0, PCM_IN, &cfg);
        if (p && pcm_is_ready(p))
            return p;
        if (p) {
            fprintf(stderr, "recorder: %s\n", pcm_get_error(p));
            pcm_close(p);
        }
    }
    epass_audio_release(&capture_focus);
    return NULL;
}

static void release_input(void)
{
    if (input_pcm)
        pcm_close(input_pcm);
    input_pcm = NULL;
    epass_audio_release(&capture_focus);
}

static void release_player(void)
{
    if (player_ready)
        music_audio_destroy(&player);
    player_ready = false;
}

static void reserve_input(unsigned rate)
{
    if (input_pcm && input_rate != rate)
        release_input();
    if (!input_pcm) {
        input_pcm = open_capture(rate);
        input_rate = rate;
    }
}

/* Reserve the device without reading samples or starting pre-roll on Home. */
void prime_audio(Settings settings)
{
    if (!active && !player_ready)
        reserve_input(rates[settings.value[RATE]]);
}

unsigned mark_recording(void)
{
    unsigned result = 0;
    pthread_mutex_lock(&lock);
    if (meter.samples && !meter.done && mark_count < 98) {
        if (!mark_count || meter.samples > marks[mark_count-1])
            marks[mark_count++] = meter.samples;
        result = mark_count;
    }
    pthread_mutex_unlock(&lock);
    return result;
}

unsigned recording_marks_ms(unsigned *out,unsigned cap)
{
    pthread_mutex_lock(&lock);
    unsigned n=mark_count<cap ? mark_count : cap;
    if (!meter.rate) n=0;
    for (unsigned i=0;i<n;i++) out[i]=(unsigned)((uint64_t)marks[i]*1000/meter.rate);
    pthread_mutex_unlock(&lock);
    return n;
}

/* Markers use capture samples including pre-roll. Translate only after a
 * segment has closed, outside the PCM thread and without holding the lock. */
static unsigned save_marks(const Writer *w, unsigned base)
{
    unsigned samples[128], count, used=0, ms[128];
    pthread_mutex_lock(&lock);
    count=mark_count;
    memcpy(samples,marks,sizeof(unsigned)*count);
    pthread_mutex_unlock(&lock);
    for (unsigned i=0;i<count;i++) {
        unsigned offset=samples[i]-base;
        if (samples[i]>base && offset<=w->samples)
            ms[used++]=(unsigned)((uint64_t)(offset-1)*1000/w->rate);
    }
    Clip clip={.id=w->id,.samples=w->samples,.rate=w->rate};
    if (used && !write_clip_cue(&clip,ms,used)) return 0;
    return used;
}

void jump_to_marker(unsigned ms)
{
    if (ms<=INT32_MAX) atomic_store(&marker_seek_ms,(int)ms);
}

bool next_marker(Clip clip)
{
    unsigned ms[128],count=read_clip_marks(&clip,ms,128);
    if (!count) return false;
    unsigned target=ms[0];
    for (unsigned i=0;i<count;i++) {
        if (ms[i]>player.elapsed_ms+100) {target=ms[i];break;}
    }
    jump_to_marker(target);
    return true;
}

static unsigned marks_ready(unsigned base,unsigned written)
{
    pthread_mutex_lock(&lock);
    unsigned count=0;
    for (unsigned i=0;i<mark_count;i++)
        if (marks[i]>base && marks[i]-base<=written) ++count;
    pthread_mutex_unlock(&lock);
    return count;
}

static unsigned split_samples(unsigned rate)
{
    const int split[] = {0, 10, 30, 60};
    int interval = split[config.value[SPLIT]];
    return interval ? rate * 60 * interval : 0x70000000u;
}

static void *write_loop(void *arg)
{
    Writer *w = arg;
    unsigned segment_start = 0, saved_marks=0;
    unsigned rate = rates[config.value[RATE]], limit = split_samples(rate);
    if (!begin_file(w, rate)) {
        fail(storage_last_error());
        return NULL;
    }
    pthread_mutex_lock(&lock);
    meter.id = w->id;
    pthread_mutex_unlock(&lock);
    while (!discard) {
        pthread_mutex_lock(&lock);
        while (head == tail && !input_done)
            pthread_cond_wait(&available, &lock);
        unsigned n = head - tail, index = tail % CAPACITY;
        pthread_mutex_unlock(&lock);
        if (!n || discard)
            break;
        if (n > CAPACITY - index)
            n = CAPACITY - index;
        if (n > 8192)
            n = 8192;
        if (w->samples == limit) {
            if (!finish_file(w, false)) {
                fail("分段保存失败");
                break;
            }
            if (marks_ready(segment_start,w->samples) && !save_marks(w,segment_start)) lost_marks=true;
            segment_start += w->samples;
            saved_marks=0;
            if (!begin_file(w, rate)) {
                fail(storage_last_error());
                break;
            }
            pthread_mutex_lock(&lock);
            meter.id = w->id;
            pthread_mutex_unlock(&lock);
        }
        if (n > limit - w->samples)
            n = limit - w->samples;
        if (!append_file(w, ring + index, n)) {
            fail("写入失败，请检查 SD 卡");
            break;
        }
        pthread_mutex_lock(&lock);
        tail += n;
        pthread_mutex_unlock(&lock);
        unsigned ready=marks_ready(segment_start,w->samples);
        if (ready>saved_marks) {
            saved_marks=save_marks(w,segment_start);
            if (!saved_marks) saved_marks=ready; /* final save retries */
        }
    }
    if (!finish_file(w, discard))
        fail("保存失败，请检查 SD 卡");
    else if (discard) {
        Clip clip={.id=w->id};
        discard_clip_cue(&clip);
    } else if (w->samples) {
        if (marks_ready(segment_start,w->samples) && !save_marks(w,segment_start)) lost_marks=true;
        if (lost_marks) fail("录音已保存，标记写入失败");
    }
    return NULL;
}

typedef struct {
    int prev, high, alpha, gain, automatic, peak, count;
    uint64_t sum;
    int last_db, manual;
} Processor;

static void process(Processor *d, const int16_t *input, int16_t *mono, unsigned n, Meter *m)
{
    int db = gain_db;
    if (db != d->last_db) {
        d->last_db = db;
        d->manual = lround(pow(10.0, db / 20.0) * 4096);
    }
    int target = d->manual * d->automatic / 4096;
    int delta = target - d->gain;
    int left = 0, right = 0;
    for (unsigned i = 0; i < n; i++) {
        int x;
        {
            int l = input[2 * i], r = input[2 * i + 1];
            if (abs(l) > left)
                left = abs(l);
            if (abs(r) > right)
                right = abs(r);
            x = config.value[CHANNEL] == 2 ? (l + r) / 2 : config.value[CHANNEL] ? r : l;
            if (d->alpha) {
                d->high = (int)(((int64_t)d->alpha * (d->high + x - d->prev)) / 32768);
                d->prev = x;
                x = d->high;
            }
        }
        int gain = delta ? d->gain + delta * (int)(i + 1) / (int)n : target;
        int y = (int)(((int64_t)x * gain) / 4096);
        if (!config.value[LIMIT] && abs(y) >= 32760)
            m->clipped = 51;
        if (config.value[LIMIT] && abs(y) > 28000) {
            int excess = abs(y) - 28000;
            int soft = 28000 + (int)((int64_t)4600 * excess / (4600 + excess));
            y = y < 0 ? -soft : soft;
        }
        if (y > 32767)
            y = 32767;
        if (y < -32768)
            y = -32768;
        mono[i] = y;
        int amplitude = abs(y);
        if (amplitude > d->peak)
            d->peak = amplitude;
        d->sum += (uint64_t)amplitude * amplitude;
        if (++d->count == (int)m->rate / 50) {
            double rms = sqrt((double)d->sum / d->count);
            if (m->clipped)
                --m->clipped;
            if (d->peak >= 32)
                m->silent = 0;
            else if (m->silent < 100)
                ++m->silent;
            double dbfs = 20 * log10((rms * .7 + d->peak * .3 + 1) / 32768.0);
            m->wave[m->bars++ % 128] = d->peak >= 32760 ? 255 : (uint8_t)fmax(1, 100 + dbfs * 1.8);
            if (config.value[AGC]) {
                int ceiling = config.value[AGC] == 1 ? 8192 : 16384;
                if (d->peak > 24576)
                    d->automatic -= d->automatic / 8;
                else if (rms > 180 && rms < 3600)
                    d->automatic += 48;
                else if (rms < 100 && d->automatic > 4096)
                    d->automatic -= 24;
                if (d->automatic < 1024)
                    d->automatic = 1024;
                if (d->automatic > ceiling)
                    d->automatic = ceiling;
            }
            d->count = d->peak = 0;
            d->sum = 0;
        }
    }
    /* Input overload must be detected before DC filtering, mixing and limiting. */
    if ((config.value[CHANNEL] != 1 && left >= 32760) ||
        (config.value[CHANNEL] != 0 && right >= 32760))
        m->clipped = 50;
    d->gain = target;
    m->peak[0] = left;
    m->peak[1] = right;
    m->samples += n;
}

static bool publish(Meter *m, const int16_t *mono, unsigned n, bool writing, unsigned keep)
{
    pthread_mutex_lock(&lock);
    if (writing || keep) {
        if (head - tail + n > CAPACITY) {
            pthread_mutex_unlock(&lock);
            fail("写入过慢，录音已停止");
            return false;
        }
        unsigned start = head % CAPACITY;
        unsigned first = n > CAPACITY - start ? CAPACITY - start : n;
        memcpy(ring + start, mono, first * 2);
        memcpy(ring, mono + first, (n - first) * 2);
        head += n;
        if (writing)
            pthread_cond_signal(&available);
        else if (head - tail > keep)
            tail = head - keep;
    }
    m->id = meter.id;
    m->error = meter.error;
    meter = *m;
    pthread_mutex_unlock(&lock);
    return true;
}

static void stream(struct pcm *pcm, unsigned rate)
{
    int16_t stereo[BLOCK * 2], mono[BLOCK];
    Processor d = {.automatic = 4096, .last_db = -100};
    int hz = cutoffs[config.value[FILTER]];
    if (hz)
        d.alpha = lround(32768 * exp(-6.283185307 * hz / rate));
    Meter m = {.rate = rate};
    unsigned limit = minutes[config.value[TIMER]] * 60 * rate;
    const unsigned lengths[] = {0, 1, 3, 5};
    unsigned keep = lengths[config.value[PREROLL]] * rate;
    Writer writer = {0};
    pthread_t disk;
    bool writing = false;
    while (!stop && !failed) {
        int n = pcm_readi(pcm, stereo, BLOCK);
        if (n <= 0) {
            fail("麦克风读取中断");
            break;
        }
        if (!writing && (operation == RECORD || atomic_load(&promote))) {
            /* Only the capture worker changes ring ownership, at a complete PCM block. */
            m.pre_samples = m.samples = head - tail;
            if (!m.samples) {
                memset(m.wave, 0, sizeof m.wave);
                m.bars = 0;
                d.count = d.peak = 0;
                d.sum = 0;
            }
            if (pthread_create(&disk, NULL, write_loop, &writer)) {
                fail("写入线程启动失败");
                break;
            }
            writing = true;
        }
        if (paused)
            continue;
        if (writing && limit && (unsigned)n > limit - m.samples)
            n = limit - m.samples;
        process(&d, stereo, mono, n, &m);
        if (!publish(&m, mono, n, writing, keep))
            break;
        if (writing && limit && m.samples >= limit)
            break;
    }
    if (writing) {
        pthread_mutex_lock(&lock);
        input_done = true;
        pthread_cond_signal(&available);
        pthread_mutex_unlock(&lock);
        pthread_join(disk, NULL);
    }
}

static void *audio_loop(void *unused)
{
    (void)unused;
    unsigned rate = rates[config.value[RATE]];
    reserve_input(rate);
    if (!input_pcm)
        fail(errno == EWOULDBLOCK || errno == EAGAIN ? "音频设备被占用" : "采集不可用，检查声卡或采样率");
    else {
        stream(input_pcm, rate);
        /* Drop the DMA queue, including pre-roll, but retain the codec handle. */
        if (pcm_stop(input_pcm) != 0 || failed)
            release_input();
    }
    pthread_mutex_lock(&lock);
    meter.done = true;
    pthread_mutex_unlock(&lock);
    return NULL;
}

void stop_audio(bool drop)
{
    if (listening) {
        music_audio_stop(&player);
        listening = false;
        return;
    }
    if (!active)
        return;
    discard = drop;
    stop = true;
    pthread_join(worker, NULL);
    active = false;
}

void shutdown_audio(void)
{
    stop_audio(false);
    release_input();
    release_player();
}

void start_audio(Operation op, Settings settings, Clip clip)
{
    if (op == RECORD && active && operation == PREVIEW && !promote && !failed &&
        config.value[RATE] == settings.value[RATE]) {
        promote = true;
        return;
    }
    stop_audio(false);
    promote = false;
    operation = op;
    config = settings;
    source = clip;
    gain_db = settings.value[AGC] ? 0 : settings.value[GAIN] - 12;
    head = tail = 0;
    input_done = false;
    paused = failed = stop = discard = false;
    seek_seconds = 0;
    marker_seek_ms = -1;
    mark_count = 0;
    lost_marks = false;
    meter = (Meter){.rate = op == PLAY ? clip.rate : (unsigned)rates[settings.value[RATE]],
                    .id = clip.id};
    if (op == PLAY) {
        char path[128];
        snprintf(path, sizeof path, REC_DIR "/REC_%04u.wav", clip.id);
        char *tracks[] = {path};
        release_input();
        if (!player_ready) {
            music_audio_init(&player, PLAY_MODE_NORMAL);
            player.keep_pcm = true;
            player_ready = true;
        }
        player.volume = volume;
        listening = music_audio_play_queue(&player, tracks, 1, 0, 0);
        if (!listening) {
            release_player();
            meter.done = true;
            meter.error = "无法启动试听";
        }
        return;
    }
    release_player();
    active = pthread_create(&worker, NULL, audio_loop, NULL) == 0;
    if (!active) {
        meter.done = true;
        meter.error = "音频线程启动失败";
    }
}
