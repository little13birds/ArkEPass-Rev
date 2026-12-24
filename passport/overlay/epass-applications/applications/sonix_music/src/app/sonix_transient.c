#define _POSIX_C_SOURCE 200809L
#include "sonix_app.h"
#include "sonix_paths.h"
#include "epass_audio_focus.h"
#include "epass_widgets.h"
#include <errno.h>
#include <fcntl.h>
#include <sound/asound.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <tinyalsa/asoundlib.h>
#include <string.h>
#include <stdio.h>
#include <time.h>
#include <unistd.h>

/* One foreground app, one diagnostic session. Only the UI changes ownership.
 * Never store microphone samples or forward them into the playback buffer. */
enum { RATE_HZ = 48000, PERIOD = 512, GUARD_MS = 200 };
typedef struct {
    struct pcm *pcm;
    pthread_t thread;
    bool active, input;
    atomic_bool halt;
    atomic_int error;
    atomic_uint frames;
} stream_t;

enum { ONLY_RX, ZERO_TX, HOLD_TX, HOLD_PM, HOLD_RX, MODE_COUNT };
enum phase { SELECT_MODE, RELEASE_MUSIC, TX_ON, RX_ON, RX_OFF, TX_OFF, FAILED };
static struct {
    lv_obj_t *panel, *title, *value, *desc;
    unsigned mode, rounds;
    enum phase phase;
    uint32_t guard_at;
    bool waiting, visible, log_failed;
    int error;
    stream_t tx, rx;
    FILE *log;
    int pm_fd;
    bool check_pm;
    uint32_t stopped_at;
} test = {.pm_fd = -1};

static int descriptor(stream_t *s) { return pcm_get_file_descriptor(s->pcm); }
static void rest(void) { nanosleep(&(struct timespec){.tv_nsec = 2000000}, NULL); }

static int status_of(stream_t *s)
{
    if (!s->pcm)
        return -1;
    struct snd_pcm_status st = {0};
    return ioctl(descriptor(s), SNDRV_PCM_IOCTL_STATUS, &st) == 0 ? (int)st.state : -2;
}

static void note(const char *event, int result)
{
    if (!test.log)
        return;
    if (fprintf(test.log, "%u,%c,%u,%s,%d,%d,%d,%u,%u\n", now_ms(), 'A' + test.mode, test.rounds,
                event, result, status_of(&test.tx), status_of(&test.rx),
                atomic_load(&test.tx.frames), atomic_load(&test.rx.frames)) < 0 ||
        fflush(test.log) != 0)
        test.log_failed = true;
}

/* On this ASoC kernel opening a substream takes a runtime PM reference.
 * Do not configure the playback substream or feed its FIFO. Unlike forcing
 * power/control=on, the kernel drops this reference even if the app crashes. */
static int hold_controller(void)
{
    if (test.pm_fd >= 0)
        return 0;
    int card = music_codec_card();
    if (card < 0)
        return ENODEV;
    char path[64];
    snprintf(path, sizeof path, "/dev/snd/pcmC%dD0p", card);
    int fd = open(path, O_WRONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0)
        return errno;
    struct snd_pcm_status st = {0};
    int rc = ioctl(fd, SNDRV_PCM_IOCTL_STATUS, &st);
    if (rc < 0 || st.state != SNDRV_PCM_STATE_OPEN) {
        int err = rc < 0 ? errno : EBUSY;
        close(fd);
        return err;
    }
    test.pm_fd = fd;
    note("pm_fd_open", 0);
    return 0;
}

/* This reports driver power state only. It cannot measure BCLK or FSYNC. */
static void observe_pm(void)
{
    char status[32] = {0};
    test.check_pm = false;
    FILE *f = fopen("/sys/bus/platform/devices/1c22000.i2s/power/runtime_status", "r");
    if (!f) {
        note("pm_unknown", errno);
        return;
    }
    int n = fscanf(f, "%31s", status);
    fclose(f);
    if (n != 1) {
        note("pm_unknown", EIO);
        return;
    }
    note(!strcmp(status, "active")      ? "pm_active"
         : !strcmp(status, "suspended") ? "pm_suspended"
                                        : "pm_other",
         0);
}

static enum phase first_action(void)
{
    return test.mode == ZERO_TX || test.mode == HOLD_TX ? TX_ON : RX_ON;
}

static void *pump(void *arg)
{
    stream_t *s = arg;
    int16_t block[PERIOD * 2] = {0};
    const unsigned long request =
        s->input ? SNDRV_PCM_IOCTL_READI_FRAMES : SNDRV_PCM_IOCTL_WRITEI_FRAMES;
    uint32_t progress = now_ms();
    while (!atomic_load(&s->halt)) {
        struct snd_xferi x = {.buf = block, .frames = PERIOD};
        int rc = ioctl(descriptor(s), request, &x);
        int n = rc < 0 ? -errno : (int)x.result;
        if (n > 0) {
            atomic_fetch_add(&s->frames, (unsigned)n);
            progress = now_ms();
        } else if (n == -EAGAIN || n == -EINTR || n == 0) {
            if (now_ms() - progress > 600u) {
                atomic_store(&s->error, ETIMEDOUT);
                break;
            }
            rest();
        } else {
            atomic_store(&s->error, -n);
            break;
        }
    }
    return NULL;
}

static int diagnostic_focus = -1;

static int begin_stream(stream_t *s, bool input)
{
    if (s->active)
        return EBUSY;
    if (diagnostic_focus < 0) {
        diagnostic_focus = epass_audio_acquire();
        if (diagnostic_focus < 0) return EBUSY;
    }
    s->input = input;
    atomic_store(&s->halt, false);
    atomic_store(&s->error, 0);
    atomic_store(&s->frames, 0);
    if (!s->pcm) {
        int card = music_codec_card();
        if (card < 0)
            return ENODEV;
        struct pcm_config cfg = {.channels = 2,
                                 .rate = RATE_HZ,
                                 .format = PCM_FORMAT_S16_LE,
                                 .period_size = PERIOD,
                                 .period_count = 8,
                                 .start_threshold = input ? 1 : 2 * PERIOD,
                                 .stop_threshold = 8 * PERIOD};
        s->pcm = pcm_open(card, 0, input ? PCM_IN : PCM_OUT, &cfg);
        if (!s->pcm || !pcm_is_ready(s->pcm)) {
            int err = errno ? errno : EIO;
            if (s->pcm) {
                pcm_close(s->pcm);
                s->pcm = NULL;
            }
            return err;
        }
        int fd = descriptor(s), flags = fcntl(fd, F_GETFL);
        if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0)
            return errno;
        note(input ? "rx_open" : "tx_open", 0);
    }
    if (pcm_prepare(s->pcm) < 0)
        return errno ? errno : EIO;
    if (input && pcm_start(s->pcm) < 0)
        return errno ? errno : EIO;
    int err = pthread_create(&s->thread, NULL, pump, s);
    if (err)
        return err;
    s->active = true;
    return 0;
}

static int drain_tx(stream_t *s)
{
    uint32_t start = now_ms();
    for (;;) {
        if (ioctl(descriptor(s), SNDRV_PCM_IOCTL_DRAIN) == 0)
            return 0;
        if (errno != EAGAIN && errno != EINTR)
            return errno;
        if (status_of(s) == SNDRV_PCM_STATE_SETUP)
            return 0;
        if (now_ms() - start > 400u)
            return ETIMEDOUT;
        rest();
    }
}

static int end_stream(stream_t *s, bool keep)
{
    int err = 0;
    if (s->active) {
        atomic_store(&s->halt, true);
        pthread_join(s->thread, NULL);
        s->active = false;
        err = atomic_load(&s->error);
        if (!s->input && !err) {
            err = drain_tx(s);
            note("tx_drain", err);
        }
        if ((s->input || err) && pcm_stop(s->pcm) < 0 && !err)
            err = errno ? errno : EIO;
        note(s->input ? "rx_stop" : "tx_stop", err);
    }
    if (s->pcm && (!keep || err)) {
        pcm_close(s->pcm);
        s->pcm = NULL;
        note(s->input ? "rx_close" : "tx_close", err);
    }
    return err;
}

static void release_test(void)
{
    int rx = end_stream(&test.rx, false);
    int tx = end_stream(&test.tx, false);
    test.check_pm = false;
    if (test.pm_fd >= 0) {
        close(test.pm_fd);
        test.pm_fd = -1;
        note("pm_fd_close", 0);
    }
    note("exit", rx ? rx : tx);
    if (test.log && fclose(test.log))
        test.log_failed = true;
    test.log = NULL;
    test.waiting = false;
    epass_audio_release(&diagnostic_focus);
}

static const char *const modes[] = {"A  仅采集", "B  静音后关闭", "C  保持静音输出",
                                    "D  保持控制器", "E  保留采集句柄"};
static const char *const actions[] = {"选择实验",     "停止音乐并释放声卡", "开启 TX 静音",
                                      "开启 RX 采集", "停止 RX 采集",       "排空并关闭 TX",
                                      "实验中止"};
static void render_test(void)
{
    char text[256];
    if (test.phase == SELECT_MODE) {
        lv_label_set_text(test.title, "音频瞬态测试");
        snprintf(text, sizeof text, "<  %s  >", modes[test.mode]);
        lv_label_set_text(test.value, text);
        const char *tips[] = {"只开关麦克风，不启动播放", "先送零，再采集，最后关闭输出",
                              "保持输出，反复启停采集", "只保留设备引用，每次重开采集",
                              "不启动播放，复用采集配置"};
        snprintf(text, sizeof text, "%s\n48 kHz · 16 bit · 不保存录音%s", tips[test.mode],
                 test.log_failed ? "\n日志写入失败" : "");
    } else {
        lv_label_set_text(test.title, modes[test.mode]);
        lv_label_set_text(test.value, test.waiting ? "静音保护中" : actions[test.phase]);
        if (test.phase == FAILED)
            snprintf(text, sizeof text, "设备错误 %d，按 4 返回%s", test.error,
                     test.log_failed ? "\n日志写入失败" : "");
        else if (test.phase == RELEASE_MUSIC)
            snprintf(text, sizeof text, "先按 3 停止播放，再手动开始");
        else
            snprintf(text, sizeof text, "TX %s    RX %s    已完成 %u 次\n%s%s",
                     test.tx.active ? "静音" : "关", test.rx.active ? "采集" : "停", test.rounds,
                     test.waiting ? "请稍候，再按 3" : "按 3 执行上方动作",
                     test.log_failed ? " · 日志不可用" : "");
    }
    lv_label_set_text(test.desc, text);
    lv_obj_center(test.panel);
}

static void fail_test(int err)
{
    test.error = err;
    note("error", err);
    release_test();
    test.phase = FAILED;
    render_test();
}

void transient_tick(void)
{
    if (!test.visible)
        return;
    int err = test.tx.active ? atomic_load(&test.tx.error) : 0;
    if (!err && test.rx.active)
        err = atomic_load(&test.rx.error);
    if (err) {
        fail_test(err);
        return;
    }
    if (test.check_pm && now_ms() - test.stopped_at >= 300u)
        observe_pm();
    if (test.waiting) {
        uint32_t elapsed = now_ms() - test.guard_at;
        if (elapsed >= GUARD_MS &&
            atomic_load(&test.tx.frames) >= RATE_HZ * GUARD_MS / 1000 + 8 * PERIOD) {
            test.waiting = false;
            note("guard_ready", 0);
            render_test();
        }
    }
}

void transient_open(sonix_app_t *app)
{
    if (app->bench_active) {
        notify("请先结束解码测试");
        return;
    }
    if (!test.panel)
        epass_choice_dialog_init(app->platform.width, app->platform.height, app->font_body,
                                 app->font_mini, &test.panel, &test.title, &test.value, &test.desc,
                                 "1 / 2  选组    3  确认    4  返回");
    cursor_cancel(app);
    epass_key_indicator_clear(&app->key_indicator);
    test.phase = SELECT_MODE;
    test.visible = true;
    test.log_failed = false;
    lv_obj_remove_flag(test.panel, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(test.panel);
    render_test();
}

static void select_test(sonix_app_t *app)
{
    test.rounds = 0;
    atomic_store(&test.rx.frames, 0);
    atomic_store(&test.tx.frames, 0);
    mkdir(SONIX_DATA_DIR, 0755);
    test.log = fopen(SONIX_DATA_DIR "/transient.csv", "a");
    test.log_failed = !test.log;
    if (test.log && ftell(test.log) == 0)
        fprintf(test.log, "ms,group,cycles,event,error,tx_state,rx_state,tx_frames,rx_frames\n");
    note("select", 0);
    test.phase = (app->audio.active || app->audio.idle_pcm) ? RELEASE_MUSIC : (first_action());
}

void transient_close(void)
{
    if (!test.visible)
        return;
    release_test();
    lv_obj_add_flag(test.panel, LV_OBJ_FLAG_HIDDEN);
    test.visible = false;
}

void transient_dispose(void)
{
    transient_close();
    test.panel = NULL;
}

bool transient_visible(void) { return test.visible; }

void transient_key(sonix_app_t *app, hal_key_t key)
{
    if (key == HAL_KEY_4) {
        if (test.phase == SELECT_MODE) {
            transient_close();
            return;
        }
        release_test();
        test.phase = SELECT_MODE;
        render_test();
        return;
    }
    if (test.phase == SELECT_MODE && (key == HAL_KEY_1 || key == HAL_KEY_2)) {
        test.mode = (test.mode + (key == HAL_KEY_1 ? MODE_COUNT - 1 : 1)) % MODE_COUNT;
        render_test();
        return;
    }
    if (key != HAL_KEY_3 || test.waiting || test.phase == FAILED)
        return;
    int err = 0;
    switch (test.phase) {
    case SELECT_MODE:
        select_test(app);
        break;
    case RELEASE_MUSIC:
        state_commit(app, SONIX_PERSIST_QUEUE);
        music_audio_release_device(&app->audio);
        note("music_released", 0);
        test.phase = first_action();
        break;
    case TX_ON:
        note("tx_request", 0);
        err = begin_stream(&test.tx, false);
        test.guard_at = now_ms();
        test.waiting = true;
        test.phase = RX_ON;
        break;
    case RX_ON:
        if (test.check_pm)
            observe_pm();
        note("rx_request", 0);
        err = begin_stream(&test.rx, true);
        if (!err && test.mode == HOLD_PM)
            err = hold_controller();
        test.phase = RX_OFF;
        break;
    case RX_OFF:
        err = end_stream(&test.rx, test.mode == HOLD_TX || test.mode == HOLD_RX);
        if (!err) {
            ++test.rounds;
            test.check_pm = true;
            test.stopped_at = now_ms();
        }
        test.phase = test.mode == ZERO_TX ? TX_OFF : RX_ON;
        if (test.tx.active) {
            test.guard_at = now_ms();
            test.waiting = true;
        }
        break;
    case TX_OFF:
        err = end_stream(&test.tx, false);
        test.phase = TX_ON;
        break;
    default:
        return;
    }
    if (err) {
        fail_test(err);
        return;
    }
    note("step", 0);
    render_test();
}
