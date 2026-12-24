/* ARM/LVGL simulation. Run from an empty temporary directory. */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdio.h>
#define VIDEO_DIR "clips"
#include "../src/ui/ui.c"

static unsigned position, seeks, starts, gain;
static bool ended, paused;
int mediaplayer_play_video(mediaplayer_t *mp, const char *file)
{
    mp->display_width = 640;
    mp->display_height = 360;
    mp->frame_duration_us = 33333;
    assert(access(file, R_OK) == 0);
    paused = false;
    starts++;
    position = 0;
    return 0;
}
void vp_platform_show_ui(vp_platform_t *p, int h) { p->ui_height = h; }
int mediaplayer_stop(mediaplayer_t *mp)
{
    (void)mp;
    return 0;
}
mp_status_t mediaplayer_get_status(mediaplayer_t *mp)
{
    (void)mp;
    return MP_STATUS_PLAYING;
}
void mediaplayer_set_volume(mediaplayer_t *mp, unsigned v)
{
    (void)mp;
    gain = v;
}
void mediaplayer_set_paused(mediaplayer_t *mp, bool v)
{
    (void)mp;
    paused = v;
}
bool mediaplayer_get_paused(mediaplayer_t *mp)
{
    (void)mp;
    return paused;
}
bool mediaplayer_take_finished(mediaplayer_t *mp)
{
    (void)mp;
    bool v = ended;
    ended = false;
    return v;
}
uint32_t mediaplayer_get_position_ms(mediaplayer_t *mp)
{
    (void)mp;
    return position;
}
uint32_t mediaplayer_get_duration_ms(mediaplayer_t *mp)
{
    (void)mp;
    return 360000;
}
int mediaplayer_seek_ms(mediaplayer_t *mp, uint32_t pos)
{
    (void)mp;
    seeks++;
    position = pos;
    return 0;
}
static void tap(vp_ui_t *ui, vp_key_t key)
{
    vp_key_event_t event = {.pressed = true, .key = key};
    vp_ui_handle_key_event(ui, &event);
    event.pressed = false;
    vp_ui_handle_key_event(ui, &event);
}
static void hold_confirm(vp_ui_t *ui)
{
    vp_key_event_t e = {.pressed = true, .key = VP_KEY_ENTER};
    vp_ui_handle_key_event(ui, &e);
    ui->confirm_at -= CONFIRM_HOLD_MS;
    vp_ui_tick(ui);
    e.pressed = false;
    vp_ui_handle_key_event(ui, &e);
}
static void hold_back(vp_ui_t *ui)
{
    vp_key_event_t e = {.pressed = true, .key = VP_KEY_BACK};
    vp_ui_handle_key_event(ui, &e);
    ui->back_at -= CONFIRM_HOLD_MS;
    vp_ui_tick(ui);
    e.pressed = false;
    vp_ui_handle_key_event(ui, &e);
}
static void finish(vp_ui_t *ui)
{
    position = 0;
    paused = true;
    ended = true;
    vp_ui_tick(ui);
}
static void flush(lv_display_t *d, const lv_area_t *a, uint8_t *data)
{
    (void)a;
    (void)data;
    lv_display_flush_ready(d);
}
static uint16_t buf[360 * 640];
static void render(lv_display_t *d, const char *file)
{
    lv_obj_invalidate(lv_screen_active());
    lv_refr_now(d);
    FILE *f = fopen(file, "wb");
    assert(f && fwrite(buf, 1, sizeof buf, f) == sizeof buf);
    fclose(f);
}
static void choose_tile(vp_ui_t *ui, unsigned tile)
{
    if (!ui->at_home)
        tap(ui, VP_KEY_BACK);
    assert(ui->at_home);
    for (unsigned n = 0; ui->tile != tile && n < HOME_COUNT; ++n)
        tap(ui, VP_KEY_NEXT);
    assert(ui->tile == tile);
    tap(ui, VP_KEY_ENTER);
}

int main(void)
{
    assert(mkdir(VIDEO_DIR, 0700) == 0);
    lv_init();
    vp_platform_t p = {.width = 360, .height = 640, .bar_height = 90};
    p.display = lv_display_create(360, 640);
    lv_display_set_color_format(p.display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_flush_cb(p.display, flush);
    lv_display_set_buffers(p.display, buf, NULL, sizeof buf, LV_DISPLAY_RENDER_MODE_DIRECT);
    mediaplayer_t mp = {0};
    vp_ui_t *ui = vp_ui_create(&p, &mp, NULL);
    tap(ui, VP_KEY_ENTER);
    assert(!ui->at_home && !ui->playing && !starts);
    tap(ui, VP_KEY_BACK);
    choose_tile(ui, HOME_LAST);
    assert(ui->at_home && !starts);
    tap(ui, VP_KEY_BACK);
    assert(ui->should_exit);
    vp_ui_destroy(ui);
    const char *names[] = {"01  海边的夏天.mp4", "02  Piano Concert.MP4", "03  午后小镇.mp4",
                           "04  一个比较长的测试文件名称  Full Length Video.mp4"};
    char file[300];
    for (unsigned i = 0; i < 15; i++) {
        if (i < 4)
            snprintf(file, sizeof file, "clips/%s", names[i]);
        else
            snprintf(file, sizeof file, "clips/%02u  Episode.mp4", i + 1);
        assert(epass_replace_file(file, "test", 4));
        if (i == 1)
            assert(truncate(file, 52428800) == 0); /* sparse mock movie */
    }
    ui = vp_ui_create(&p, &mp, NULL);
    assert(ui && ui->at_home && ui->browse_model.files.count == 15);
    render(p.display, "video-home.raw");
    choose_tile(ui, HOME_FILES);
    ui->selected = 3;
    refresh_list(ui);
    assert(strstr(lv_label_get_text(ui->picker.text[3]), "        ") != NULL);
    ui->selected = 0;
    refresh_list(ui);
    for (int i = 0; i < 14; i++)
        tap(ui, VP_KEY_NEXT);
    assert(ui->selected == 14 && ui->picker.first == 4);
    tap(ui, VP_KEY_ENTER);
    assert(ui->playing && p.ui_height == 0);
    tap(ui, VP_KEY_NEXT);
    assert(gain == 21 && p.ui_height == 32);
    tap(ui, VP_KEY_ENTER);
    tap(ui, VP_KEY_ENTER);
    assert(paused && ui->menu);
    tap(ui, VP_KEY_BACK);
    assert(ui->playing && !ui->menu && p.ui_height == 0);
    tap(ui, VP_KEY_BACK);
    tap(ui, VP_KEY_ENTER);
    assert(ui->playing);
    tap(ui, VP_KEY_BACK);
    for (int i = 0; i < 13; i++)
        tap(ui, VP_KEY_PREV);
    tap(ui, VP_KEY_ENTER);
    position = 83000;
    tap(ui, VP_KEY_BACK);
    vp_ui_destroy(ui);
    ui = vp_ui_create(&p, &mp, NULL);
    assert(ui->selected == 1);
    assert(ui->history.count == 2);
    vp_history_t recent = {0};
    for (int i = 0; i < 22; ++i) {
        vp_seen_t item = {0};
        snprintf(item.id.name, sizeof item.id.name, "%d.mp4", i);
        history_add(&recent, item);
    }
    assert(recent.count == HISTORY_LIMIT && find_seen(&recent, "0.mp4") == -1);
    history_add(&recent, recent.rec[9]);
    assert(recent.count == HISTORY_LIMIT && !strcmp(recent.rec[0].id.name, "12.mp4"));
    choose_tile(ui, HOME_FILES);
    hold_confirm(ui);
    assert(ui->popup_ui.visible && ui->popup_ui.tag == 1 && ui->popup_ui.count == 3);
    render(p.display, "video-menu.raw");
    tap(ui, VP_KEY_NEXT);
    tap(ui, VP_KEY_ENTER);
    assert(ui->details_ui.visible);
    render(p.display, "video-details.raw");
    tap(ui, VP_KEY_ENTER);
    assert(!ui->details_ui.visible && !ui->playing);
    hold_confirm(ui);
    tap(ui, VP_KEY_NEXT);
    tap(ui, VP_KEY_ENTER);
    assert(ui->details_ui.visible);
    tap(ui, VP_KEY_BACK);
    choose_tile(ui, HOME_HISTORY);
    assert(ui->subpage == SHOW_HISTORY);
    render(p.display, "recent.raw");
    tap(ui, VP_KEY_ENTER);
    assert(ui->asking && ui->selected == 1);
    tap(ui, VP_KEY_BACK);
    choose_tile(ui, HOME_SETTINGS);
    tap(ui, VP_KEY_PREV);
    tap(ui, VP_KEY_PREV);
    tap(ui, VP_KEY_ENTER);
    tap(ui, VP_KEY_NEXT);
    tap(ui, VP_KEY_ENTER);
    assert(ui->opts.value[OPT_ROT] == 1);
    choose_tile(ui, HOME_FILES);
    render(p.display, "videos.raw");
    tap(ui, VP_KEY_ENTER);
    assert(ui->asking && !ui->playing);
    epass_key_indicator_clear(&ui->indicator);
    render(p.display, "resume.raw");
    tap(ui, VP_KEY_BACK);
    assert(!ui->asking && !ui->playing);
    tap(ui, VP_KEY_ENTER);
    tap(ui, VP_KEY_ENTER);
    assert(mp.orientation == 1 && ui->playing && seeks == 1 && position == 83000);
    ended = true;
    position = 0;
    paused = true;
    vp_ui_tick(ui);
    assert(ui->menu && paused && access(LAST_VIDEO, F_OK) != 0);
    tap(ui, VP_KEY_BACK);
    tap(ui, VP_KEY_BACK);
    tap(ui, VP_KEY_ENTER);
    position = 34000;
    tap(ui, VP_KEY_BACK);
    tap(ui, VP_KEY_ENTER);
    tap(ui, VP_KEY_NEXT);
    tap(ui, VP_KEY_ENTER);
    assert(ui->playing && position == 0 && access(LAST_VIDEO, F_OK) != 0);
    position = 61000;
    tap(ui, VP_KEY_BACK);
    assert(epass_replace_file("clips/02  Piano Concert.MP4", "changed", 7));
    tap(ui, VP_KEY_ENTER);
    assert(ui->playing && !ui->asking && position == 0);
    hold_back(ui);
    assert(ui->volume_ui.visible && p.ui_height == 84 && !ui->menu);
    tap(ui, VP_KEY_NEXT);
    assert(gain == 21);
    render(p.display, "video-volume.raw");
    tap(ui, VP_KEY_BACK);
    assert(!ui->volume_ui.visible && ui->playing && !p.ui_height);
    tap(ui, VP_KEY_ENTER);
    hold_confirm(ui);
    assert(ui->popup_ui.visible && ui->popup_ui.tag == 2);
    tap(ui, VP_KEY_BACK);
    assert(ui->menu && !paused && !ui->popup_ui.visible);
    tap(ui, VP_KEY_BACK);
    tap(ui, VP_KEY_BACK);
    for (int i = 1; i < 14; i++)
        tap(ui, VP_KEY_NEXT);
    assert(ui->picker.first == 4 && ui->selected == 14);
    choose_tile(ui, HOME_SETTINGS);
    assert(ui->settings && !ui->playing && !ui->editing);
    tap(ui, VP_KEY_ENTER);
    tap(ui, VP_KEY_NEXT);
    tap(ui, VP_KEY_BACK);
    vp_options_t stored = {0};
    assert(!ui->editing && ui->opts.value[OPT_END] == END_PAUSE &&
           options_load(SETTINGS_FILE, &stored) && stored.value[OPT_ROT] == 1 &&
           stored.value[OPT_END] == END_PAUSE);
    tap(ui, VP_KEY_ENTER);
    tap(ui, VP_KEY_NEXT);
    tap(ui, VP_KEY_NEXT);
    epass_key_indicator_clear(&ui->indicator);
    render(p.display, "video-choice.raw");
    tap(ui, VP_KEY_ENTER);
    assert(ui->opts.value[OPT_END] == END_NEXT);
    epass_key_indicator_clear(&ui->indicator);
    render(p.display, "video-settings.raw");
    tap(ui, VP_KEY_NEXT);
    tap(ui, VP_KEY_ENTER);
    tap(ui, VP_KEY_NEXT);
    tap(ui, VP_KEY_ENTER);
    tap(ui, VP_KEY_NEXT);
    tap(ui, VP_KEY_ENTER);
    tap(ui, VP_KEY_NEXT);
    tap(ui, VP_KEY_ENTER);
    choose_tile(ui, HOME_FILES);
    assert(!ui->settings && !ui->should_exit && ui->picker.first == 4 && ui->selected == 14);
    assert(lv_obj_has_flag(ui->option_values[0], LV_OBJ_FLAG_HIDDEN));
    tap(ui, VP_KEY_ENTER);
    finish(ui);
    assert(!ui->playing && ui->selected == 14);
    tap(ui, VP_KEY_PREV);
    tap(ui, VP_KEY_ENTER);
    finish(ui);
    assert(ui->playing && ui->selected == 14 && !paused && !ui->menu);
    position = 48000;
    tap(ui, VP_KEY_BACK);
    vp_ui_destroy(ui);
    ui = vp_ui_create(&p, &mp, NULL);
    assert(ui->selected == 14 && ui->opts.value[OPT_END] == END_NEXT &&
           ui->opts.value[OPT_RESUME] == RESUME_AUTO);
    choose_tile(ui, HOME_LAST);
    assert(ui->playing && position == 48000 && !ui->asking);
    tap(ui, VP_KEY_ENTER);
    tap(ui, VP_KEY_NEXT);
    assert(ui->target == 58000);
    tap(ui, VP_KEY_BACK);
    ui->opts.value[OPT_END] = END_REPEAT_ALL;
    finish(ui);
    assert(ui->playing && ui->selected == 0 && !paused);
    ui->opts.value[OPT_END] = END_REPEAT_ONE;
    unsigned count = starts;
    finish(ui);
    assert(ui->playing && ui->selected == 0 && !paused && count == starts);
    ui->opts.value[OPT_END] = END_LIST;
    finish(ui);
    assert(!ui->playing && !ui->should_exit);
    tap(ui, VP_KEY_ENTER);
    position = 67000;
    tap(ui, VP_KEY_BACK);
    choose_tile(ui, HOME_SETTINGS);
    tap(ui, VP_KEY_NEXT);
    tap(ui, VP_KEY_ENTER);
    tap(ui, VP_KEY_NEXT);
    tap(ui, VP_KEY_ENTER);
    assert(ui->opts.value[OPT_RESUME] == RESUME_NEVER && !ui->saved.ms &&
           access(LAST_VIDEO, F_OK) != 0);
    choose_tile(ui, HOME_FILES);
    tap(ui, VP_KEY_ENTER);
    assert(!ui->asking && ui->playing && !position);
    position = 70000;
    tap(ui, VP_KEY_BACK);
    assert(access(LAST_VIDEO, F_OK) != 0);
    vp_ui_destroy(ui);
    vp_options_t old = {0};
    assert(epass_replace_file(SETTINGS_FILE, "V1 211\n", 7));
    assert(options_load(SETTINGS_FILE, &old) && old.value[OPT_END] == 2 && !old.value[OPT_ROT]);
    assert(epass_replace_file(SETTINGS_FILE, "V2 2113\n", 8));
    assert(options_load(SETTINGS_FILE, &old) && old.value[OPT_ROT] == 3 && !old.value[OPT_SUBS]);
    old.value[OPT_SUBS] = 1;
    assert(options_save(SETTINGS_FILE, &old));
    old = (vp_options_t){0};
    assert(options_load(SETTINGS_FILE, &old) && old.value[OPT_SUBS] == 1);
    assert(epass_replace_file(SETTINGS_FILE, "V1 999\n", 7));
    ui = vp_ui_create(&p, &mp, NULL);
    assert(!ui->opts.value[0] && !ui->opts.value[1] && !ui->opts.value[2]);
    assert(unlink(SETTINGS_FILE) == 0 && mkdir(SETTINGS_FILE, 0700) == 0);
    choose_tile(ui, HOME_SETTINGS);
    tap(ui, VP_KEY_ENTER);
    tap(ui, VP_KEY_NEXT);
    tap(ui, VP_KEY_ENTER);
    assert(ui->opts.value[0] == END_PAUSE && *lv_label_get_text(ui->status));
    assert(rmdir(SETTINGS_FILE) == 0);
    choose_tile(ui, HOME_FILES);
    tap(ui, VP_KEY_ENTER);
    assert(unlink("clips/02  Piano Concert.MP4") == 0);
    ui->opts.value[OPT_END] = END_NEXT;
    finish(ui);
    assert(!ui->playing && !ui->should_exit && *lv_label_get_text(ui->status));
    vp_ui_destroy(ui);
    ui = vp_ui_create(&p, &mp, file);
    ui->opts.value[OPT_END] = END_REPEAT_ALL;
    finish(ui);
    assert(ui->playing && paused && ui->menu);
    puts("PASS: volume overlay, settings persistence, cancel, malformed/unwritable config, EOF "
         "modes, missing file, external");
    vp_ui_destroy(ui);
    /* Nested directory browsing derived from the catalog index. */
    assert(mkdir("clips/Sub", 0700) == 0);
    assert(epass_replace_file("clips/Sub/inner.mp4", "test", 4));
    ui = vp_ui_create(&p, &mp, NULL);
    assert(ui);
    choose_tile(ui, HOME_FILES);
    assert(!strcmp(lv_label_get_text(ui->picker.status), ""));
    size_t dir_row = SIZE_MAX;
    for (size_t i = 0; i < ui->browse_model.files.count; ++i) {
        if (ui->browse_model.dir_flags && ui->browse_model.dir_flags[i] && !strcmp(ui->browse_model.files.names[i], "Sub/")) {
            dir_row = i;
            break;
        }
    }
    assert(dir_row != SIZE_MAX);
    if (dir_row < EPASS_PICKER_ROWS) {
        assert(!lv_obj_has_flag(ui->picker.tag[dir_row], LV_OBJ_FLAG_HIDDEN));
        assert(!strcmp(lv_label_get_text(ui->picker.tag[dir_row]), "[目录]"));
        assert(!strcmp(lv_label_get_text(ui->picker.text[dir_row]), "Sub"));
    }
    open_subpage(ui, SHOW_INFO);
    assert(ui->details_ui.visible);
    epass_details_close(&ui->details_ui);
    assert(!ui->details_ui.visible);
    size_t before_repeat = ui->selected;
    vp_key_event_t repeat = {.key = VP_KEY_NEXT, .pressed = true, .repeat = true};
    vp_ui_handle_key_event(ui, &repeat);
    assert(ui->selected == (before_repeat + 3 < ui->browse_model.files.count ? before_repeat + 3
                                                                  : ui->browse_model.files.count - 1));
    ui->selected = dir_row;
    refresh_list(ui);
    tap(ui, VP_KEY_ENTER);
    assert(!strcmp(ui->browse_model.browse_dir, "Sub") && ui->browse_model.files.count == 1 && ui->browse_model.dir_flags &&
           !ui->browse_model.dir_flags[0] && !strcmp(ui->browse_model.files.names[0], "Sub/inner.mp4"));
    assert(!strcmp(lv_label_get_text(ui->picker.text[0]), "inner.mp4"));
    assert(lv_obj_has_flag(ui->picker.tag[0], LV_OBJ_FLAG_HIDDEN));
    tap(ui, VP_KEY_ENTER);
    assert(ui->playing && !strcmp(ui->current.name, "Sub/inner.mp4"));
    assert(find_seen(&ui->history, "Sub/inner.mp4") >= 0);
    tap(ui, VP_KEY_BACK);
    assert(!ui->playing);
    tap(ui, VP_KEY_BACK);
    assert(ui->browse_model.browse_dir[0] == 0 && ui->selected == dir_row);
    vp_ui_destroy(ui);
    ui = vp_ui_create(&p, &mp, NULL);
    assert(ui && find_seen(&ui->history, "Sub/inner.mp4") >= 0);
    vp_ui_destroy(ui);
    puts("PASS: video UI, directory scan, volume, pause, resume, restart, EOF, replacement");
}
