#include "port/platform.h"
#include "player/mediaplayer.h"
#include "player/video_audio.h"
#include "ui/ui.h"
#include "utils/log.h"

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
    vp_platform_t platform;
    mediaplayer_t mp;
    vp_ui_t *ui = NULL;
    int result = 1;

    if(argc > 2) {
        fprintf(stderr, "usage: %s [/path/to/video]\n", argv[0]);
        return 2;
    }
    signal(SIGINT, stop_signal);
    signal(SIGTERM, stop_signal);

    FILE *probe_log = NULL;
    if (access("/sd/video/display-test.txt", F_OK) == 0) {
        probe_log = fopen("/sd/video/display-test.log", "a");
        if (probe_log) {
            log_add_fp(probe_log, LOG_INFO);
            log_info("starting video display test");
        } else {
            perror("video display test log");
        }
    }
    if(!vp_platform_init(&platform)) {
        fprintf(stderr, "failed to initialize DRM/LVGL/input\n");
        goto cleanup_log;
    }
    if(mediaplayer_init(&mp, &platform.drm, platform.width, platform.height) < 0)
        goto cleanup_platform;
    vp_audio_set_session(true);
    ui = vp_ui_create(&platform, &mp, argc == 2 ? argv[1] : NULL);
    if(!ui) goto cleanup_player;

    while(!stopping && !vp_ui_should_exit(ui)) {
        vp_key_event_t ev;
        while(vp_platform_read_key_event(&platform, &ev))
            vp_ui_handle_key_event(ui, &ev);
        vp_ui_tick(ui);
        uint32_t wait = lv_timer_handler();
        uint32_t probe_wait = vp_platform_probe_tick(&platform);
        if(wait > probe_wait) wait = probe_wait;
        if(wait < 2) wait = 2;
        if(wait > 20) wait = 20;
        usleep(wait * 1000);
    }
    result = 0;
    vp_ui_destroy(ui);
cleanup_player:
    mediaplayer_stop(&mp);
    mediaplayer_destroy(&mp);
    vp_audio_set_session(false);
cleanup_platform:
    vp_platform_destroy(&platform);
cleanup_log:
    if (probe_log)
        fclose(probe_log);
    return result;
}
