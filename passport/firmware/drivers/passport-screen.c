// SPDX-License-Identifier: GPL-2.0-only
/* Observe the onboard LRADC without grabbing events or touching brightness. */
#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <linux/input.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/ioctl.h>
#include <unistd.h>

#ifndef POWER_PATH
#define POWER_PATH "/sys/class/backlight/backlight/bl_power"
#endif

static int panel(void)
{
    int fd = open(POWER_PATH, O_RDONLY);
    char c;
    if (fd < 0) return -1;
    int result = read(fd, &c, 1) == 1 ? c - '0' : -1;
    close(fd);
    return result;
}

static void handle(struct input_event e)
{
    static int64_t start = -1, last = -1;
    static int dropping;
    if (e.type == EV_SYN && e.code == SYN_DROPPED) {
        dropping = 1;
        start = -1;
    }
    if (e.type == EV_SYN && e.code == SYN_REPORT) dropping = 0;
    if (dropping || e.type != EV_KEY || e.code != KEY_0 || e.value == 2) return;
    int64_t t = (int64_t)e.input_event_sec * 1000000 + e.input_event_usec;
    if (e.value == 1) {
        if (start < 0) start = t;
        return;
    }
    if (start < 0) return;
    int64_t duration = t - start;
    start = -1;
    if (duration < 0 || duration >= 600000 || (last >= 0 && t >= last && t-last < 180000))
        return;
    int state = panel();
    if (state != 0 && state != 4) return;
    int fd = open(POWER_PATH, O_WRONLY);
    if (fd < 0) return;
    if (write(fd, state ? "0\n" : "4\n", 2) == 2) last = t;
    close(fd);
}

#ifndef SCREEN_TEST
static int keypad(void)
{
    glob_t paths = {0};
    int fd = -1;
    if (glob("/dev/input/event*", 0, NULL, &paths)) return -1;
    for (size_t i = 0; i < paths.gl_pathc; i++) {
        struct input_id id;
        unsigned long mask = 0;
        fd = open(paths.gl_pathv[i], O_RDONLY | O_CLOEXEC);
        if (fd < 0) continue;
        if (ioctl(fd, EVIOCGID, &id) == 0 && id.bustype == BUS_HOST &&
            ioctl(fd, EVIOCGBIT(EV_KEY, sizeof mask), &mask) > 0 &&
            (mask & (1UL << KEY_0)) && (mask & (1UL << KEY_4))) break;
        close(fd);
        fd = -1;
    }
    globfree(&paths);
    return fd;
}

int main(void)
{
    for (;;) {
        int fd = keypad();
        if (fd < 0) { sleep(1); continue; }
        struct input_event e;
        while (read(fd, &e, sizeof e) == sizeof e) handle(e);
        close(fd);
        handle((struct input_event){.type=EV_SYN,.code=SYN_DROPPED});
        sleep(1);
    }
}
#endif
