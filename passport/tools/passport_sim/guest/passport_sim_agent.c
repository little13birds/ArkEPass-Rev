#define _GNU_SOURCE

#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <linux/uinput.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <unistd.h>

#include "sim_protocol.h"

/* Matches struct sim_aud_ctl_evt in passport_sim_audio.c */
struct sim_aud_ctl_evt {
    uint32_t type; /* 1=pb_fmt(rate,ch,bits), 2=cap_ctl(active,rate,ch,bits), 3=vol(pct,0,0,0) */
    uint32_t a;
    uint32_t b;
    uint32_t c;
    uint32_t d;
};

static volatile sig_atomic_t g_running = 1;

struct agent_ctx {
    int uinput_fd;
    int fb_dev;
    int imu_dev;
    int aud_dev;
    int aud_ctl;
    int vdec_dev;

    int p_fb;
    int p_ctrl;
    int p_aud;
    int p_imu;
    int p_vid;

    pthread_mutex_t aud_tx_mu;
    pthread_mutex_t vid_tx_mu;
};

static void on_sig(int sig)
{
    (void)sig;
    g_running = 0;
}

static int read_all(int fd, void *buf, size_t n)
{
    uint8_t *p = (uint8_t *)buf;
    size_t got = 0;
    while (got < n && g_running) {
        ssize_t r = read(fd, p + got, n - got);
        if (r < 0) {
            if (errno == EINTR) continue;
            if (errno == EAGAIN) {
                struct pollfd pfd = { .fd = fd, .events = POLLIN };
                (void)poll(&pfd, 1, 50);
                continue;
            }
            return -1;
        }
        if (r == 0) return -1;
        got += (size_t)r;
    }
    return got == n ? 0 : -1;
}

static int write_all(int fd, const void *buf, size_t n)
{
    const uint8_t *p = (const uint8_t *)buf;
    size_t sent = 0;
    while (sent < n && g_running) {
        ssize_t r = write(fd, p + sent, n - sent);
        if (r < 0) {
            if (errno == EINTR) continue;
            if (errno == EAGAIN) {
                struct pollfd pfd = { .fd = fd, .events = POLLOUT };
                (void)poll(&pfd, 1, 50);
                continue;
            }
            return -1;
        }
        if (r == 0) return -1;
        sent += (size_t)r;
    }
    return sent == n ? 0 : -1;
}

static int send_pkt_locked(int fd, pthread_mutex_t *mu, uint16_t type,
                           const void *payload, uint32_t len)
{
    sim_pkt_hdr_t hdr = { EPAS_SIM_MAGIC, type, 0, len };
    int rc;
    pthread_mutex_lock(mu);
    rc = write_all(fd, &hdr, sizeof(hdr));
    if (rc == 0 && len > 0 && payload)
        rc = write_all(fd, payload, len);
    pthread_mutex_unlock(mu);
    return rc;
}

static int open_port(const char *symlink_path, const char *fallback_path)
{
    int fd = open(symlink_path, O_RDWR | O_CLOEXEC);
    if (fd < 0 && fallback_path)
        fd = open(fallback_path, O_RDWR | O_CLOEXEC);
    return fd;
}

static int create_sim_keypad(void)
{
    int fd = open("/dev/uinput", O_WRONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
        perror("passport-sim-agent: open /dev/uinput");
        return -1;
    }
    ioctl(fd, UI_SET_EVBIT, EV_KEY);
    ioctl(fd, UI_SET_EVBIT, EV_SYN);
    const int keys[] = { KEY_0, KEY_1, KEY_2, KEY_3, KEY_4, KEY_UP, KEY_DOWN, KEY_ENTER, KEY_ESC };
    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); ++i)
        ioctl(fd, UI_SET_KEYBIT, keys[i]);

    struct uinput_setup usetup;
    memset(&usetup, 0, sizeof(usetup));
    usetup.id.bustype = BUS_HOST;
    usetup.id.vendor  = 0x1D6B;
    usetup.id.product = 0x0101;
    usetup.id.version = 1;
    snprintf(usetup.name, sizeof(usetup.name), "passport-sim-keypad");
    if (ioctl(fd, UI_DEV_SETUP, &usetup) < 0 || ioctl(fd, UI_DEV_CREATE) < 0) {
        perror("passport-sim-agent: uinput setup/create");
        close(fd);
        return -1;
    }
    return fd;
}

static void emit_evdev(int uinput_fd, uint16_t type, uint16_t code, int32_t value)
{
    struct input_event ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = type;
    ev.code = code;
    ev.value = value;
    (void)write(uinput_fd, &ev, sizeof(ev));
}

static void inject_key(int uinput_fd, uint16_t code, uint8_t value)
{
    if (uinput_fd < 0) return;
    emit_evdev(uinput_fd, EV_KEY, code, value ? 1 : 0);
    emit_evdev(uinput_fd, EV_SYN, SYN_REPORT, 0);
}

static uint8_t read_bl_power(void)
{
    int fd = open("/sys/class/backlight/backlight/bl_power", O_RDONLY);
    if (fd < 0) return 0;
    char c = '0';
    if (read(fd, &c, 1) != 1) c = '0';
    close(fd);
    return (c == '0') ? 0u : 4u;
}

/* Thread 1: Display framebuffer + backlight -> sim.fb (dirty-rect delta streaming) */
static void *fb_thread(void *arg)
{
    struct agent_ctx *ctx = (struct agent_ctx *)arg;
    const size_t stride = (size_t)EPAS_DISP_W * 4u;
    const size_t fb_bytes = stride * EPAS_DISP_H;
    uint8_t *fb_buf = (uint8_t *)malloc(fb_bytes);
    uint8_t *prev_buf = (uint8_t *)malloc(fb_bytes);
    uint8_t *rect_buf = (uint8_t *)malloc(fb_bytes);
    uint32_t fb_seq = 0;
    uint8_t last_bl = 0;
    bool have_prev = false;
    if (!fb_buf || !prev_buf || !rect_buf) {
        free(fb_buf); free(prev_buf); free(rect_buf);
        return NULL;
    }

    while (g_running) {
        struct pollfd pfd = { .fd = ctx->fb_dev, .events = POLLIN };
        int pr = poll(&pfd, 1, 25);
        uint8_t bl = read_bl_power();
        bool need_fb = (pr > 0 && (pfd.revents & POLLIN)) || (bl != last_bl);
        if (!need_fb) continue;

        ssize_t r = pread(ctx->fb_dev, fb_buf, fb_bytes, 0);
        if (r != (ssize_t)fb_bytes) continue;

        if (!have_prev || bl != last_bl) {
            sim_pkt_hdr_t hdr = {
                EPAS_SIM_MAGIC, SIM_MSG_FB_FRAME, 0,
                (uint32_t)(sizeof(sim_fb_hdr_t) + fb_bytes)
            };
            sim_fb_hdr_t fh = { ++fb_seq, EPAS_DISP_W, EPAS_DISP_H, bl, 0, 0 };
            if (write_all(ctx->p_fb, &hdr, sizeof(hdr)) != 0 ||
                write_all(ctx->p_fb, &fh, sizeof(fh)) != 0 ||
                write_all(ctx->p_fb, fb_buf, fb_bytes) != 0) {
                break;
            }
            memcpy(prev_buf, fb_buf, fb_bytes);
            have_prev = true;
            last_bl = bl;
            continue;
        }

        /* Compute tight dirty bounding box (cuts cursor/UI traffic ~30-400x) */
        int min_x = EPAS_DISP_W, min_y = EPAS_DISP_H, max_x = -1, max_y = -1;
        for (int y = 0; y < EPAS_DISP_H; ++y) {
            const uint32_t *cur_row = (const uint32_t *)(fb_buf + (size_t)y * stride);
            const uint32_t *old_row = (const uint32_t *)(prev_buf + (size_t)y * stride);
            if (memcmp(cur_row, old_row, stride) == 0) continue;
            if (y < min_y) min_y = y;
            if (y > max_y) max_y = y;
            int lx = 0;
            while (lx < EPAS_DISP_W && cur_row[lx] == old_row[lx]) ++lx;
            int rx = EPAS_DISP_W - 1;
            while (rx > lx && cur_row[rx] == old_row[rx]) --rx;
            if (lx < min_x) min_x = lx;
            if (rx > max_x) max_x = rx;
        }
        if (max_x < 0 || max_y < 0) continue;

        uint16_t rx = (uint16_t)min_x;
        uint16_t ry = (uint16_t)min_y;
        uint16_t rw = (uint16_t)(max_x - min_x + 1);
        uint16_t rh = (uint16_t)(max_y - min_y + 1);
        size_t rect_bytes = (size_t)rw * rh * 4u;

        if (rect_bytes * 2u >= fb_bytes) {
            /* >50% changed (e.g. full video): send full frame directly */
            sim_pkt_hdr_t hdr = {
                EPAS_SIM_MAGIC, SIM_MSG_FB_FRAME, 0,
                (uint32_t)(sizeof(sim_fb_hdr_t) + fb_bytes)
            };
            sim_fb_hdr_t fh = { ++fb_seq, EPAS_DISP_W, EPAS_DISP_H, bl, 0, 0 };
            if (write_all(ctx->p_fb, &hdr, sizeof(hdr)) != 0 ||
                write_all(ctx->p_fb, &fh, sizeof(fh)) != 0 ||
                write_all(ctx->p_fb, fb_buf, fb_bytes) != 0) {
                break;
            }
        } else {
            size_t rstride = (size_t)rw * 4u;
            for (int y = 0; y < rh; ++y) {
                memcpy(rect_buf + (size_t)y * rstride,
                       fb_buf + (size_t)(ry + y) * stride + (size_t)rx * 4u,
                       rstride);
            }
            sim_pkt_hdr_t hdr = {
                EPAS_SIM_MAGIC, SIM_MSG_FB_RECT, 0,
                (uint32_t)(sizeof(sim_fb_rect_hdr_t) + rect_bytes)
            };
            sim_fb_rect_hdr_t rhdr = { ++fb_seq, rx, ry, rw, rh, bl, 0, 0 };
            if (write_all(ctx->p_fb, &hdr, sizeof(hdr)) != 0 ||
                write_all(ctx->p_fb, &rhdr, sizeof(rhdr)) != 0 ||
                write_all(ctx->p_fb, rect_buf, rect_bytes) != 0) {
                break;
            }
        }
        memcpy(prev_buf, fb_buf, fb_bytes);
        last_bl = bl;
    }
    free(rect_buf);
    free(prev_buf);
    free(fb_buf);
    return NULL;
}

static void graceful_shutdown(bool do_reboot)
{
    sync();
    /* Stop app supervisor first so /sd has no open file descriptors */
    (void)system("/etc/init.d/S01app stop >/dev/null 2>&1");
    for (int i = 0; i < 20; ++i) {
        if (system("pidof app_360 app_720 system_maintenance quick_start >/dev/null 2>&1") != 0)
            break;
        if (i == 12)
            (void)system("killall -9 app_360 app_720 system_maintenance quick_start >/dev/null 2>&1");
        usleep(50000);
    }
    sync();
    /* Cleanly unmount /sd so Linux vfat clears the FAT32 dirty bit (bpb[65]) */
    if (system("umount /sd >/dev/null 2>&1") != 0) {
        usleep(100000);
        (void)system("umount /sd >/dev/null 2>&1 || umount -l /sd >/dev/null 2>&1");
    }
    sync();
    /* Hand off to BusyBox init so rcK + umount -a -r cleanly finalize rootfs (vda) */
    pid_t pid = fork();
    if (pid == 0) {
        execl(do_reboot ? "/sbin/reboot" : "/sbin/poweroff",
              do_reboot ? "reboot" : "poweroff", (char *)NULL);
        _exit(127);
    }
    if (pid < 0)
        reboot(do_reboot ? RB_AUTOBOOT : RB_POWER_OFF);
}

/* Thread 2: sim.ctrl -> /dev/uinput + power/reboot */
static void *ctrl_thread(void *arg)
{
    struct agent_ctx *ctx = (struct agent_ctx *)arg;
    while (g_running) {
        struct pollfd pfd = { .fd = ctx->p_ctrl, .events = POLLIN };
        int pr = poll(&pfd, 1, 100);
        if (pr <= 0 || !(pfd.revents & POLLIN)) continue;

        sim_pkt_hdr_t hdr;
        if (read_all(ctx->p_ctrl, &hdr, sizeof(hdr)) != 0) break;
        if (hdr.magic != EPAS_SIM_MAGIC) continue;
        if (hdr.type == SIM_MSG_CTRL_KEY && hdr.len == sizeof(sim_key_pkt_t)) {
            sim_key_pkt_t k;
            if (read_all(ctx->p_ctrl, &k, sizeof(k)) == 0)
                inject_key(ctx->uinput_fd, k.key_code, k.value);
        } else if (hdr.type == SIM_MSG_CTRL_CMD && hdr.len == sizeof(sim_cmd_pkt_t)) {
            sim_cmd_pkt_t c;
            if (read_all(ctx->p_ctrl, &c, sizeof(c)) == 0) {
                if (c.cmd == SIM_CMD_POWEROFF) {
                    graceful_shutdown(false);
                    break;
                } else if (c.cmd == SIM_CMD_REBOOT) {
                    graceful_shutdown(true);
                    break;
                } else if (c.cmd == SIM_CMD_SYNC_SD) {
                    sync();
                }
            }
        } else if (hdr.len > 0 && hdr.len <= 4096) {
            uint8_t sink[4096];
            if (read_all(ctx->p_ctrl, sink, hdr.len) != 0) break;
        }
    }
    return NULL;
}

/* Thread 3: sim.imu -> /dev/passport_sim_imu */
static void *imu_thread(void *arg)
{
    struct agent_ctx *ctx = (struct agent_ctx *)arg;
    while (g_running) {
        struct pollfd pfd = { .fd = ctx->p_imu, .events = POLLIN };
        int pr = poll(&pfd, 1, 100);
        if (pr <= 0 || !(pfd.revents & POLLIN)) continue;

        sim_pkt_hdr_t hdr;
        if (read_all(ctx->p_imu, &hdr, sizeof(hdr)) != 0) break;
        if (hdr.magic != EPAS_SIM_MAGIC) continue;
        if (hdr.type == SIM_MSG_IMU_SAMPLE && hdr.len == sizeof(sim_imu_pkt_t)) {
            sim_imu_pkt_t s;
            if (read_all(ctx->p_imu, &s, sizeof(s)) == 0 && ctx->imu_dev >= 0)
                (void)write(ctx->imu_dev, &s, sizeof(s));
        } else if (hdr.len > 0 && hdr.len <= 4096) {
            uint8_t sink[4096];
            if (read_all(ctx->p_imu, sink, hdr.len) != 0) break;
        }
    }
    return NULL;
}

/* Thread 4: ALSA playback PCM + control events -> sim.audio */
static void *aud_pb_thread(void *arg)
{
    struct agent_ctx *ctx = (struct agent_ctx *)arg;
    uint8_t *aud_buf = (uint8_t *)malloc(32768);
    if (!aud_buf) return NULL;

    {
        sim_audio_fmt_t fmt = { 48000u, 2u, 16u };
        (void)send_pkt_locked(ctx->p_aud, &ctx->aud_tx_mu, SIM_MSG_AUDIO_FMT,
                              &fmt, sizeof(fmt));
    }

    while (g_running) {
        struct pollfd pfds[2];
        nfds_t nfds = 0;
        int idx_ctl = -1, idx_pb = -1;
        if (ctx->aud_ctl >= 0) {
            idx_ctl = (int)nfds;
            pfds[nfds++] = (struct pollfd){ .fd = ctx->aud_ctl, .events = POLLIN };
        }
        if (ctx->aud_dev >= 0) {
            idx_pb = (int)nfds;
            pfds[nfds++] = (struct pollfd){ .fd = ctx->aud_dev, .events = POLLIN };
        }
        if (nfds == 0) break;
        int pr = poll(pfds, nfds, 50);
        if (pr <= 0) continue;

        /* Always forward control/format changes BEFORE draining PCM samples */
        if (idx_ctl >= 0 && (pfds[idx_ctl].revents & POLLIN)) {
            struct sim_aud_ctl_evt ev;
            while (read(ctx->aud_ctl, &ev, sizeof(ev)) == (ssize_t)sizeof(ev)) {
                if (ev.type == 1) {
                    sim_audio_fmt_t fmt = { ev.a, (uint16_t)ev.b, (uint16_t)(ev.c ? ev.c : 16u) };
                    (void)send_pkt_locked(ctx->p_aud, &ctx->aud_tx_mu, SIM_MSG_AUDIO_FMT,
                                          &fmt, sizeof(fmt));
                } else if (ev.type == 2) {
                    sim_audio_cap_ctl_t ctl = { ev.a, ev.b, (uint16_t)ev.c, (uint16_t)(ev.d ? ev.d : 16u) };
                    (void)send_pkt_locked(ctx->p_aud, &ctx->aud_tx_mu, SIM_MSG_AUDIO_CAP_CTL,
                                          &ctl, sizeof(ctl));
                } else if (ev.type == 3) {
                    uint32_t v = ev.a;
                    (void)send_pkt_locked(ctx->p_aud, &ctx->aud_tx_mu, SIM_MSG_AUDIO_VOL,
                                          &v, sizeof(v));
                }
            }
        }

        /* Drain all queued playback PCM chunks (up to 32 KB per read) */
        if (idx_pb >= 0 && (pfds[idx_pb].revents & POLLIN)) {
            for (int iter = 0; iter < 8 && g_running; ++iter) {
                ssize_t r = read(ctx->aud_dev, aud_buf, 32768);
                if (r <= 0) break;
                if (send_pkt_locked(ctx->p_aud, &ctx->aud_tx_mu, SIM_MSG_AUDIO_PCM,
                                    aud_buf, (uint32_t)r) != 0) {
                    free(aud_buf);
                    return NULL;
                }
            }
        }
    }
    free(aud_buf);
    return NULL;
}

/* Thread 5: sim.audio capture PCM -> /dev/passport_sim_audio */
static void *aud_cap_thread(void *arg)
{
    struct agent_ctx *ctx = (struct agent_ctx *)arg;
    uint8_t cap_buf[8192];

    while (g_running) {
        struct pollfd pfd = { .fd = ctx->p_aud, .events = POLLIN };
        int pr = poll(&pfd, 1, 100);
        if (pr <= 0 || !(pfd.revents & POLLIN)) continue;

        sim_pkt_hdr_t hdr;
        if (read_all(ctx->p_aud, &hdr, sizeof(hdr)) != 0) break;
        if (hdr.magic != EPAS_SIM_MAGIC) continue;
        size_t rem = hdr.len;
        while (rem > 0 && g_running) {
            size_t chunk = rem > sizeof(cap_buf) ? sizeof(cap_buf) : rem;
            if (read_all(ctx->p_aud, cap_buf, chunk) != 0) return NULL;
            if (hdr.type == SIM_MSG_AUDIO_CAP && ctx->aud_dev >= 0)
                (void)write(ctx->aud_dev, cap_buf, chunk);
            rem -= chunk;
        }
    }
    return NULL;
}

/* Thread 6: /dev/passport_sim_vdec (RESET / REQ) -> sim.video */
static void *vdec_req_thread(void *arg)
{
    struct agent_ctx *ctx = (struct agent_ctx *)arg;
    const size_t vdec_cap = 4u * 1024u * 1024u;
    uint8_t *vdec_buf = (uint8_t *)malloc(vdec_cap);
    if (!vdec_buf) return NULL;

    while (g_running) {
        struct pollfd pfd = { .fd = ctx->vdec_dev, .events = POLLIN };
        int pr = poll(&pfd, 1, 50);
        if (pr <= 0 || !(pfd.revents & POLLIN)) continue;

        for (int iter = 0; iter < 8 && g_running; ++iter) {
            ssize_t r = read(ctx->vdec_dev, vdec_buf, vdec_cap);
            if (r <= 0) break;
            uint32_t msg_type = 0;
            if (r >= (ssize_t)sizeof(uint32_t))
                memcpy(&msg_type, vdec_buf, sizeof(msg_type));
            uint16_t pkt_type = (msg_type == 4u) ? SIM_MSG_VDEC_RESET : SIM_MSG_VDEC_REQ;
            if (send_pkt_locked(ctx->p_vid, &ctx->vid_tx_mu, pkt_type,
                                vdec_buf, (uint32_t)r) != 0) {
                free(vdec_buf);
                return NULL;
            }
        }
    }
    free(vdec_buf);
    return NULL;
}

/* Thread 7: sim.video (FRAME / DONE) -> /dev/passport_sim_vdec */
static void *vdec_rx_thread(void *arg)
{
    struct agent_ctx *ctx = (struct agent_ctx *)arg;
    const size_t vdec_cap = 4u * 1024u * 1024u;
    uint8_t *vdec_buf = (uint8_t *)malloc(vdec_cap);
    if (!vdec_buf) return NULL;

    while (g_running) {
        struct pollfd pfd = { .fd = ctx->p_vid, .events = POLLIN };
        int pr = poll(&pfd, 1, 100);
        if (pr <= 0 || !(pfd.revents & POLLIN)) continue;

        sim_pkt_hdr_t hdr;
        if (read_all(ctx->p_vid, &hdr, sizeof(hdr)) != 0) break;
        if (hdr.magic != EPAS_SIM_MAGIC) continue;
        if (hdr.len <= vdec_cap) {
            if (hdr.len > 0 && read_all(ctx->p_vid, vdec_buf, hdr.len) != 0) break;
            if ((hdr.type == SIM_MSG_VDEC_FRAME || hdr.type == SIM_MSG_VDEC_DONE) &&
                ctx->vdec_dev >= 0 && hdr.len > 0) {
                (void)write(ctx->vdec_dev, vdec_buf, hdr.len);
            }
        } else {
            uint8_t sink[4096];
            size_t rem = hdr.len;
            while (rem > 0) {
                size_t ch = rem > sizeof(sink) ? sizeof(sink) : rem;
                if (read_all(ctx->p_vid, sink, ch) != 0) {
                    free(vdec_buf);
                    return NULL;
                }
                rem -= ch;
            }
        }
    }
    free(vdec_buf);
    return NULL;
}

int main(void)
{
    signal(SIGTERM, on_sig);
    signal(SIGINT, on_sig);
    signal(SIGPIPE, SIG_IGN);

    struct agent_ctx ctx;
    memset(&ctx, 0, sizeof(ctx));
    pthread_mutex_init(&ctx.aud_tx_mu, NULL);
    pthread_mutex_init(&ctx.vid_tx_mu, NULL);

    ctx.uinput_fd = create_sim_keypad();
    ctx.fb_dev    = open("/dev/passport_sim_fb", O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    ctx.imu_dev   = open("/dev/passport_sim_imu", O_WRONLY | O_NONBLOCK | O_CLOEXEC);
    ctx.aud_dev   = open("/dev/passport_sim_audio", O_RDWR | O_NONBLOCK | O_CLOEXEC);
    ctx.aud_ctl   = open("/dev/passport_sim_audio_ctl", O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    ctx.vdec_dev  = open("/dev/passport_sim_vdec", O_RDWR | O_NONBLOCK | O_CLOEXEC);

    ctx.p_fb   = open_port("/dev/virtio-ports/sim.fb",    "/dev/vport0p1");
    ctx.p_ctrl = open_port("/dev/virtio-ports/sim.ctrl",  "/dev/vport0p2");
    ctx.p_aud  = open_port("/dev/virtio-ports/sim.audio", "/dev/vport0p3");
    ctx.p_imu  = open_port("/dev/virtio-ports/sim.imu",   "/dev/vport0p4");
    ctx.p_vid  = open_port("/dev/virtio-ports/sim.video", "/dev/vport0p5");

    fprintf(stderr,
            "passport-sim-agent (multithreaded): uinput=%d fb=%d imu=%d aud=%d ctl=%d vdec=%d ports=[%d,%d,%d,%d,%d]\n",
            ctx.uinput_fd, ctx.fb_dev, ctx.imu_dev, ctx.aud_dev, ctx.aud_ctl, ctx.vdec_dev,
            ctx.p_fb, ctx.p_ctrl, ctx.p_aud, ctx.p_imu, ctx.p_vid);

    pthread_t th[7];
    bool started[7] = { false };

    if (ctx.fb_dev >= 0 && ctx.p_fb >= 0)
        started[0] = (pthread_create(&th[0], NULL, fb_thread, &ctx) == 0);
    if (ctx.p_ctrl >= 0)
        started[1] = (pthread_create(&th[1], NULL, ctrl_thread, &ctx) == 0);
    if (ctx.p_imu >= 0)
        started[2] = (pthread_create(&th[2], NULL, imu_thread, &ctx) == 0);
    if ((ctx.aud_dev >= 0 || ctx.aud_ctl >= 0) && ctx.p_aud >= 0)
        started[3] = (pthread_create(&th[3], NULL, aud_pb_thread, &ctx) == 0);
    if (ctx.aud_dev >= 0 && ctx.p_aud >= 0)
        started[4] = (pthread_create(&th[4], NULL, aud_cap_thread, &ctx) == 0);
    if (ctx.vdec_dev >= 0 && ctx.p_vid >= 0) {
        started[5] = (pthread_create(&th[5], NULL, vdec_req_thread, &ctx) == 0);
        started[6] = (pthread_create(&th[6], NULL, vdec_rx_thread, &ctx) == 0);
    }

    while (g_running)
        usleep(100000);

    for (int i = 0; i < 7; ++i) {
        if (started[i])
            pthread_join(th[i], NULL);
    }

    pthread_mutex_destroy(&ctx.vid_tx_mu);
    pthread_mutex_destroy(&ctx.aud_tx_mu);
    if (ctx.p_vid >= 0) close(ctx.p_vid);
    if (ctx.p_fb >= 0) close(ctx.p_fb);
    if (ctx.p_ctrl >= 0) close(ctx.p_ctrl);
    if (ctx.p_aud >= 0) close(ctx.p_aud);
    if (ctx.p_imu >= 0) close(ctx.p_imu);
    if (ctx.vdec_dev >= 0) close(ctx.vdec_dev);
    if (ctx.aud_ctl >= 0) close(ctx.aud_ctl);
    if (ctx.aud_dev >= 0) close(ctx.aud_dev);
    if (ctx.imu_dev >= 0) close(ctx.imu_dev);
    if (ctx.fb_dev >= 0) close(ctx.fb_dev);
    if (ctx.uinput_fd >= 0) { ioctl(ctx.uinput_fd, UI_DEV_DESTROY); close(ctx.uinput_fd); }
    return 0;
}
