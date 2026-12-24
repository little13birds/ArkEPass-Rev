#include "audio.h"
#define main device_main
#include "main.c"
#undef main
#include <assert.h>
#include <tinyalsa/asoundlib.h>
#include <math.h>
#include <sys/stat.h>
static unsigned total, opens, closes, stops;
static atomic_int mock_level;
static int input, output;
struct pcm *pcm_open(unsigned card, unsigned dev, unsigned flags, const struct pcm_config *cfg)
{
    assert(card == 0 && dev == 0 && cfg->channels == 2);
    opens++;
    return (struct pcm *)((flags & PCM_IN) ? &input : &output);
}
int pcm_is_ready(const struct pcm *p) { return p != NULL; }
const char *pcm_get_error(const struct pcm *p)
{
    (void)p;
    return "stub";
}

int pcm_readi(struct pcm *pcm, void *data, unsigned n)
{
    assert(pcm == (struct pcm *)&input);
    int16_t *s = data;
    for (unsigned i = 0; i < n; i++) {
        s[i * 2] = (800 + 11000 * pow(sin(.00016 * total), 6)) * sin(.09 * total);
        s[i * 2 + 1] = s[i * 2] / 2;
        if (mock_level)
            s[i * 2] = s[i * 2 + 1] = mock_level == 1 ? 0 : 32767;
        total++;
    }
    usleep(2500);
    return n;
}

#include <errno.h>
#include <stdarg.h>
#include <sound/asound.h>
#include <sys/ioctl.h>
static unsigned writes, preps, drains;
FILE *__real_fopen(const char *, const char *);
FILE *__wrap_fopen(const char *path, const char *mode)
{
    return __real_fopen(strcmp(path, "/proc/asound/cards") == 0 ? "cards" : path, mode);
}
int pcm_get_file_descriptor(const struct pcm *p)
{
    assert(p == (struct pcm *)&output);
    return 73;
}
int __wrap_ioctl(int fd, unsigned long req, ...)
{
    assert(fd == 73);
    va_list args;
    va_start(args, req);
    if (req == SNDRV_PCM_IOCTL_WRITEI_FRAMES) {
        struct snd_xferi *x = va_arg(args, struct snd_xferi *);
        assert(preps);
        writes++;
        if (writes == 10) {
            errno = EPIPE;
            va_end(args);
            return -1;
        }
        x->result = writes == 2 ? x->frames / 2 : x->frames;
        usleep(3000);
    } else if (req == SNDRV_PCM_IOCTL_PREPARE)
        preps++;
    else if (req == SNDRV_PCM_IOCTL_DRAIN)
        drains++;
    else if (req == SNDRV_PCM_IOCTL_DELAY)
        *va_arg(args, snd_pcm_sframes_t *) = 0;
    else
        assert(0);
    va_end(args);
    return 0;
}
int pcm_stop(struct pcm *pcm)
{
    assert(pcm == (struct pcm *)&input);
    ++stops;
    return 0;
}
int pcm_close(struct pcm *pcm)
{
    ++closes;
    (void)pcm;
    return 0;
}
static void render(const char *name)
{
    update();
    lv_obj_invalidate(screen);
    lv_refr_now(NULL);
    char file[100];
    snprintf(file, 100, "%s.raw", name);
    FILE *f = fopen(file, "wb");
    fwrite(lv_display_get_buf_active(platform.display)->data, 1, 360 * 640 * 2, f);
    fclose(f);
}
static void wait_samples(unsigned count)
{
    for (int i = 0; i < 8000 && snapshot().samples < count; i++)
        usleep(2000);
    assert(snapshot().samples >= count);
}
static void flush(lv_display_t *d, const lv_area_t *a, uint8_t *pixels)
{
    (void)a;
    (void)pixels;
    lv_display_flush_ready(d);
}
int main(void)
{
    lv_init();
    platform.width = 360;
    platform.height = 640;
    platform.display = lv_display_create(360, 640);
    lv_display_set_flush_cb(platform.display, flush);
    static uint16_t buf[360 * 640];
    lv_display_set_buffers(platform.display, buf, NULL, sizeof buf, LV_DISPLAY_RENDER_MODE_DIRECT);
    int sizes[] = {14, 18, 23, 49};
    for (int i = 0; i < 4; i++) {
        fonts[i] = lv_freetype_font_create(FONT_BODY_PATH, LV_FREETYPE_FONT_RENDER_MODE_BITMAP,
                                           sizes[i], LV_FREETYPE_FONT_STYLE_NORMAL);
        assert(fonts[i]);
    }
    screen = lv_screen_active();
    lv_obj_set_style_bg_color(screen, lv_color_hex(BG), 0);
    lv_obj_add_event_cb(screen, draw, LV_EVENT_DRAW_MAIN, NULL);
    shared_ui_init();
    epass_key_indicator_init(&indicator, fonts[1], fonts[0]);
    recover();
    load_settings(&settings);
    home();
    render("home");
    assert(page == HOME && opens == 1 && total == 0);
    handle_key(2, false);
    wait_samples(2400);
    assert(page == MONITOR && selection == RECORD_KEY);
    handle_key(3, false);
    assert(page == HOME && opens == 1 && stops == 1 && !closes);
    handle_key(1, false);
    handle_key(2, false);
    assert(page == SETTINGS);
    render("settings");
    handle_key(1, false);
    handle_key(2, false);
    hal_input_event_t step = {.key = 1, .pressed = true}, cancel = {.key = 3, .pressed = true},
                      confirm = {.key = 2, .pressed = true};
    edit_event(&step);
    assert(editor.value == 1 && settings.value[RATE] == 0);
    render("option");
    edit_event(&cancel);
    assert(!overlay && settings.value[RATE] == 0);
    handle_key(1, false);
    handle_key(2, false);
    assert(!overlay && automatic());
    render("locked");
    handle_key(1, false);
    handle_key(2, false);
    assert(page == PROCESSING);
    handle_key(1, false);
    handle_key(1, false);
    handle_key(2, false);
    hal_input_event_t prev = {.key = 0, .pressed = true};
    edit_event(&prev);
    edit_event(&confirm);
    assert(!automatic());
    handle_key(3, false);
    handle_key(3, false);
    assert(selection == 1 && page == HOME);
    handle_key(0, false);
    handle_key(2, false);
    assert(page == MONITOR && selection == RECORD_KEY);
    handle_key(1, false);
    handle_key(2, false);
    assert(page == SETTINGS);
    handle_key(3, false);
    assert(page == MONITOR && selection == RECORD_KEY);
    wait_samples(48000);
    render("monitor");
    hal_input_event_t e = {.key = 2, .pressed = true};
    feedback(&e);
    indicator.pressed_at -= 290;
    epass_key_indicator_tick(&indicator);
    render("indicator");
    e.pressed = false;
    feedback(&e);
    indicator.released_at -= 500;
    epass_key_indicator_tick(&indicator);
    assert(list_files(&clips) == 0);
    handle_key(2, false);
    assert(page == LIVE && selection == RECORD_KEY);
    wait_samples(105000);
    handle_key(2, true);
    assert(page == LIVE && !overlay && mark_note[0]);
    char live_cue[128];
    snprintf(live_cue,sizeof live_cue,REC_DIR "/REC_%04u.cue",snapshot().id);
    for (unsigned t=0;t<1200 && access(live_cue,F_OK);t++) usleep(1000);
    assert(access(live_cue,F_OK)==0);
    handle_key(0, false);
    assert(selection == PAUSE_KEY);
    render("live");
    handle_key(2, false);
    usleep(30000);
    unsigned frozen = snapshot().samples;
    usleep(30000);
    assert(snapshot().samples == frozen);
    handle_key(2, true);
    handle_key(1, false);
    handle_key(2, false);
    assert(gain_db == 1);
    handle_key(2, true);
    render("gain");
    handle_key(3, false);
    handle_key(2, false);
    wait_samples(frozen + 8192);
    handle_key(1, false);
    handle_key(2, false);
    assert(page == RESULT && chosen.samples >= frozen + 8192);
    render("result");
    hal_input_event_t key2 = {.key = 1, .pressed = true};
    feedback(&key2);
    assert(indicator.visible);
    route_playback=true;
    play();
    assert(exiting && strstr(handoff_recording,".wav"));
    route_playback=false;exiting=0;handoff_recording[0]=0;
    handle_key(2, false);
    assert(!indicator.visible && !indicator.down);
    assert(page == PLAYBACK);
    assert(next_marker(chosen));
    wait_samples(54000);
    assert(selection == RECORD_KEY && !rows());
    render("listening");
    handle_key(2, false);
    assert(paused);
    handle_key(0, false);
    assert(selection == RECORD_KEY && paused);
    render("playback");
    assert(hold_allowed(2) && hold_allowed(3));
    handle_key(2, true);
    assert(page == PLAYBACK && clip_menu_ui.visible && clip_menu_ui.tag == MARKER_MENU_TAG);
    render("marker-menu");
    hal_input_event_t marker_confirm = {.key = HAL_KEY_3, .pressed = true};
    marker_menu_event(&marker_confirm);
    marker_confirm.pressed=false;
    marker_menu_event(&marker_confirm);
    assert(!clip_menu_ui.visible && strcmp(mark_note, "跳转到标记") == 0);
    handle_key(3, true);
    assert(volume_ui.visible);
    render("volume");
    epass_volume_overlay_hide(&volume_ui);
    usleep(35000);
    update();
    handle_key(2, false);
    assert(!paused);
    for (int k = 0; k < 3500 && page == PLAYBACK; k++) {
        usleep(1000);
        update();
    }
    fprintf(stderr, "page %d err %s writes %u preps %u drains %u samples %u\n", page,
            error_text ? error_text : "-", writes, preps, drains, view.samples);
    assert(page == RESULT);
    assert(writes > 20 && preps >= 2 && drains);
    render("result");
    handle_key(3, false);
    assert(page == MONITOR);
    handle_key(3, false);
    handle_key(0, false);
    handle_key(2, false);
    assert(page == LIBRARY && clip_count == 1);
    assert(hold_allowed(2) && hold_allowed(3));
    render("library");
    handle_key(3, true);
    assert(page == LIBRARY && volume_ui.visible);
    epass_volume_overlay_hide(&volume_ui);
    handle_key(2, true);
    assert(clip_menu_ui.visible && !hold_allowed(3));
    render("clip-menu");
    epass_popup_menu_move(&clip_menu_ui, 1);
    assert(clip_menu_ui.selected == 1);
    epass_popup_menu_close(&clip_menu_ui);
    handle_clip_menu_result((epass_dialog_result_t)(EPASS_DIALOG_ITEM_BASE + 1));
    assert(details_ui.visible && !hold_allowed(3));
    render("clip-details");
    epass_details_close(&details_ui);
    open_clip_menu_popup();
    assert(clip_menu_ui.visible);
    epass_popup_menu_close(&clip_menu_ui);
    handle_clip_menu_result((epass_dialog_result_t)(EPASS_DIALOG_ITEM_BASE + 2));
    assert(page == CLIP_RENAME && hold_allowed(2) && !hold_allowed(3));
    char orig_name[64], orig_stem[48];
    clip_display_name(&chosen, orig_name, sizeof orig_name);
    snprintf(orig_stem, sizeof orig_stem, "%s", rename_buf);
    strcpy(rename_buf, "TEST_A");
    handle_key(2, true);
    assert(page == LIBRARY && clip_count == 1 && strcmp(clips[0].name, "TEST_A.wav") == 0);
    struct stat mark_st;
    assert(stat(REC_DIR "/TEST_A.cue", &mark_st) == 0);
    handle_key(2, true);
    assert(clip_menu_ui.visible);
    epass_popup_menu_close(&clip_menu_ui);
    handle_clip_menu_result((epass_dialog_result_t)(EPASS_DIALOG_ITEM_BASE + 3));
    assert(confirm_ui.visible && confirm_ui.destructive && confirm_ui.tag == 1);
    render("clip-confirm");
    epass_confirm_close(&confirm_ui);
    handle_key(2, true);
    epass_popup_menu_close(&clip_menu_ui);
    handle_clip_menu_result((epass_dialog_result_t)(EPASS_DIALOG_ITEM_BASE + 2));
    assert(page == CLIP_RENAME);
    snprintf(rename_buf, sizeof rename_buf, "%s", orig_stem);
    handle_key(2, true);
    assert(page == LIBRARY && clip_count == 1 && strcmp(clips[0].name, orig_name) == 0);
    assert(storage_last_error()[0] != '\0');
    handle_key(3, false);
    assert(selection == 2);
    handle_key(1, false);
    settings.value[AGC] = 1;
    settings.value[GAIN] = 30;
    handle_key(2, true);
    assert(page == LIVE);
    wait_samples(96000);
    handle_key(2, true);
    assert(!overlay && gain_db == 0);
    render("auto");
    assert(hold_allowed(3));
    handle_key(3, true);
    assert(page == LIVE && volume_ui.visible);
    epass_volume_overlay_hide(&volume_ui);
    handle_key(3, false);
    assert(page == RESULT);
    assert(delete_clip_file(&chosen));
    stop_audio(false);
    assert(list_files(&clips) == 1);
    Writer w;
    assert(begin_file(&w, 16000));
    int16_t data[400] = {0};
    assert(append_file(&w, data, 400));
    fclose(w.file);
    assert(recover() == 1);
    assert(list_files(&clips) == 2 && clips[0].samples == 400);
    assert(delete_clip(clips[0].id));
    for (int i = 0; i < 4; i++) {
        settings.value[RATE] = i;
        start_audio(RECORD, settings, (Clip){0});
        wait_samples(2048);
        stop_audio(false);
        assert(!snapshot().error);
    }
    assert(list_files(&clips) == 5);
    go(MORE);
    selection = 2;
    settings.value[PREROLL] = 2;
    render("preroll");
    home();
    settings.value[RATE] = 0;
    settings.value[PREROLL] = 3;
    mock_level = 1;
    start_audio(PREVIEW, settings, (Clip){0});
    wait_samples(100000);
    assert(snapshot().silent == 100);
    mock_level = 2;
    wait_samples(112000);
    assert(snapshot().clipped);
    mock_level = 0;
    /* Cross the ring boundary with five seconds of retained 48 kHz PCM. */
    wait_samples(540000);
    start_audio(RECORD, settings, (Clip){0});
    for (int j = 0; j < 1800 && !snapshot().id; j++)
        usleep(1000);
    stop_audio(false);
    Meter wrap = snapshot();
    assert(!wrap.error && wrap.pre_samples == 240000 && wrap.samples >= 240000);
    assert(delete_clip(wrap.id));
    FILE *old_cfg = fopen(REC_DIR "/.settings", "wb");
    assert(old_cfg && fputs("0\n2\n12\n0\n0\n0\n0\n0\n1\n0\n0\n", old_cfg) >= 0);
    fclose(old_cfg);
    Settings legacy;
    load_settings(&legacy);
    assert(legacy.value[MODE] == 0 && legacy.value[RATE] == 2 && legacy.value[PREROLL] == 0);
    const unsigned pre[] = {0, 1, 3, 5};
    for (int i = 0; i < 4; i++) {
        settings.value[RATE] = 3;
        settings.value[PREROLL] = i;
        save_settings(&settings);
        Settings read;
        load_settings(&read);
        assert(read.value[PREROLL] == i);
        start_audio(PREVIEW, settings, (Clip){0});
        wait_samples(16000 * (pre[i] + 1));
        unsigned prev_opens = opens;
        start_audio(RECORD, settings, (Clip){0});
        for (int t = 0; t < 1800 && !snapshot().id; t++)
            usleep(1000);
        assert(snapshot().id && opens == prev_opens);
        wait_samples(16000 * pre[i] + 2048);
        stop_audio(false);
        Meter rec = snapshot();
        assert(!rec.error && rec.pre_samples == 16000 * pre[i]);
        Clip saved = {.id = rec.id};
        FILE *clip = open_clip(&saved);
        assert(clip && saved.samples == rec.samples);
        fclose(clip);
        assert(delete_clip(rec.id));
    }
    settings.value[PREROLL] = 0;
    settings.value[TIMER] = 1;
    settings.value[SPLIT] = 1;
    start_audio(RECORD, settings, (Clip){0});
    for (int i = 0; i < 2000 && !snapshot().done; i++)
        usleep(3000);
    assert(snapshot().done && !snapshot().error);
    stop_audio(false);
    assert(list_files(&clips) == 10);
    for (int i = 0; i < 5; i++)
        assert(clips[i].samples == 16000);
    /* Exercise the real shared WAV decoder, fade and seek with a fake ALSA device. */
    Writer ab_file;
    assert(begin_file(&ab_file, 48000));
    for (int j = 0; j < 600; j++)
        assert(append_file(&ab_file, data, 400));
    assert(finish_file(&ab_file, false));
    char path[128];
    snprintf(path, sizeof path, REC_DIR "/REC_%04u.wav", ab_file.id);
    char *tracks[] = {path};
    music_audio_t music;
    music_audio_init(&music, PLAY_MODE_NORMAL);
    /* The recorder still reserves its input after stopping recording. A
     * competing playback request must fail before opening the codec. */
    unsigned before = opens;
    assert(!music_audio_play_queue(&music, tracks, 1, 0, 0));
    assert(music.state == MUSIC_AUDIO_BUSY && opens == before);
    shutdown_audio();
    assert(music_audio_play_queue(&music, tracks, 1, 0, 0));
    for (int t = 0; t < 2500 && music.elapsed_ms < 100; t++)
        usleep(1000);
    assert(music.elapsed_ms >= 100);
    before = opens;
    start_audio(PREVIEW, settings, (Clip){0});
    for (int t = 0; t < 1000 && !snapshot().done; t++)
        usleep(1000);
    assert(snapshot().done && snapshot().error && opens == before);
    stop_audio(false);
    shutdown_audio();
    puts("PASS: PCM focus denies competing playback and capture without opening hardware");
    for (int t = 0; t < 2500 && music.elapsed_ms < 150; t++)
        usleep(1000);
    assert(music_audio_mark_ab(&music) == AB_MARKED);
    unsigned a = music.ab_start_plus_one - 1;
    for (int t = 0; t < 2500 && music.elapsed_ms < a + 1200; t++)
        usleep(1000);
    unsigned first = music.track_seq;
    assert(music_audio_mark_ab(&music) == AB_LOOPING);
    for (int t = 0; t < 4500 && music.track_seq < first + 2; t++)
        usleep(1000);
    assert(music.track_seq >= first + 2 && music.ab_end_ms && music.ab_start_plus_one == a + 1);
    assert(music_audio_mark_ab(&music) == AB_CANCELLED && !music.ab_end_ms);
    unsigned start_seq=music.track_seq;
    assert(music_audio_set_ab(&music,500,1700,500,true));
    for(int t=0;t<4500 && music.track_seq<start_seq+2;t++) usleep(1000);
    assert(music.track_seq>=start_seq+2 && music.ab_start_plus_one==501 && music.ab_end_ms==1700);
    music_audio_clear_ab(&music);
    music_audio_destroy(&music);
    /* Adjacent CUE refs must cross the boundary without re-preparing,
     * draining or opening ALSA. The physical WAV stays the decoder source. */
    char cue_path[128], ref1[140], ref2[140], ref3[140];
    snprintf(cue_path,sizeof cue_path,REC_DIR "/REC_%04u.cue",ab_file.id);
    FILE *cuefile=fopen(cue_path,"wb");
    assert(cuefile);
    fprintf(cuefile,"FILE \"REC_%04u.wav\" WAVE\n"
            "  TRACK 01 AUDIO\n    INDEX 01 00:00:00\n"
            "  TRACK 02 AUDIO\n    INDEX 01 00:01:37\n"
            "  TRACK 03 AUDIO\n    INDEX 01 00:03:00\n",ab_file.id);
    assert(!fclose(cuefile));
    snprintf(ref1,sizeof ref1,"%s/01",cue_path);
    snprintf(ref2,sizeof ref2,"%s/02",cue_path);
    snprintf(ref3,sizeof ref3,"%s/03",cue_path);
    char *segments[]={ref1,ref2,ref3};
    music_audio_init(&music,PLAY_MODE_NORMAL);
    assert(music_audio_play_queue(&music,segments,3,0,0));
    for(int t=0;t<3000 && music.elapsed_ms<150;t++) usleep(1000);
    unsigned boundary_preps=preps,boundary_drains=drains,boundary_opens=opens;
    assert(music.current_track==0 && music.duration==2);
    for(int t=0;t<3000 && music.track_seq<2;t++) usleep(1000);
    fprintf(stderr,"CUE synthetic current=%u seq=%u start=%u elapsed=%u state=%d\n",music.current_track,music.track_seq,music.segment_start_ms,music.elapsed_ms,music.state);
    assert(music.current_track==1 && music.track_seq>=2 &&
           music.segment_start_ms>=1490 && music.segment_start_ms<=1500);
    assert(preps==boundary_preps && drains==boundary_drains && opens==boundary_opens);
    char current_ref[140];
    assert(music_audio_current_path(&music,current_ref,sizeof current_ref) && !strcmp(current_ref,ref2));
    assert(music.elapsed_ms<1550);
    music_audio_destroy(&music);
    puts("PASS: CUE adjacent tracks retain PCM and decoder, virtual identity and relative time");
    assert(delete_clip(ab_file.id));
    const char *real=getenv("SONIX_CUE_REAL");
    if (real && *real) {
        char real1[1024],real2[1024];
        assert(snprintf(real1,sizeof real1,"%s/01",real)<(int)sizeof real1);
        assert(snprintf(real2,sizeof real2,"%s/02",real)<(int)sizeof real2);
        char *real_tracks[]={real1,real2};
        music_audio_init(&music,PLAY_MODE_NORMAL);
        assert(music_audio_play_queue(&music,real_tracks,2,0,216000));
        for(int t=0;t<8000 && music.state!=MUSIC_PLAYING;t++) usleep(1000);
        assert(music.state==MUSIC_PLAYING && music.current_track==0 && music.duration==218);
        boundary_preps=preps;boundary_drains=drains;boundary_opens=opens;
        for(int t=0;t<8000 && music.track_seq<2;t++) usleep(1000);
        fprintf(stderr,"CUE actual current=%u seq=%u start=%u elapsed=%u state=%d\n",music.current_track,music.track_seq,music.segment_start_ms,music.elapsed_ms,music.state);
        assert(music.current_track==1 && music.segment_start_ms==218000);
        assert(preps==boundary_preps && drains==boundary_drains && opens==boundary_opens);
        music_audio_destroy(&music);
        puts("PASS: actual Ex-Otogibanashi FLAC at 218 s boundary, no PCM reopen or drain");
    }
    puts("PASS: AB repeat on shared WAV playback worker, two passes and clear");
    printf("PASS: continuous capture and 0/1/3/5s pre-roll, timed stop and exact segmentation "
           "(scaled time),   preview, LVGL, recording, "
           "pause/resume, gain, save, playback, discard, recovery, delete, four rates\n");
    shutdown_audio();
    assert(opens == closes);
}
