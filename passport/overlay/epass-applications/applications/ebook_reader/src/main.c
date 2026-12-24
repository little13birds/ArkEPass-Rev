#include "port/platform.h"
#include "ui/ui.h"

#include <lvgl.h>
#include <signal.h>
#include <stdio.h>
#include <unistd.h>

static volatile sig_atomic_t stopping;

static void stop_signal(int signal_number)
{
    (void)signal_number;
    stopping = 1;
}

int main(int argc, char **argv)
{
    if (argc > 2) {
        fprintf(stderr, "usage: %s [/path/to/book.epub|book.txt]\n", argv[0]);
        return 2;
    }
    signal(SIGINT, stop_signal);
    signal(SIGTERM, stop_signal);

    ebook_platform_t platform;
    if (!ebook_platform_init(&platform)) {
        fprintf(stderr, "failed to initialize DRM/LVGL/input\n");
        return 1;
    }
    ebook_ui_t *ui = ebook_ui_create(&platform, argc == 2 ? argv[1] : NULL);
    if (!ui) {
        fprintf(stderr, "failed to initialize ebook UI\n");
        ebook_platform_destroy(&platform);
        return 1;
    }
    while (!stopping && !ebook_ui_should_exit(ui)) {
        hal_input_event_t event;
        while (ebook_platform_read_event(&platform, &event))
            ebook_ui_handle_key(ui, &event);
        ebook_ui_tick(ui, lv_tick_get());
        uint32_t wait = lv_timer_handler();
        if (wait < 2)
            wait = 2;
        if (wait > 20)
            wait = 20;
        usleep(wait * 1000u);
    }
    ebook_ui_destroy(ui);
    ebook_platform_destroy(&platform);
    return 0;
}
