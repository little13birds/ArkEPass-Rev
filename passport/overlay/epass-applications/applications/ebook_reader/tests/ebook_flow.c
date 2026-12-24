/* ARM/LVGL UI smoke for ebook_reader; run from a scratch dir with a book in
 * the compile-time EBOOK_DIR. It includes the real UI source, uses the real
 * crengine-ng engine and drives the four physical keys, but stubs DRM/input. */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <lvgl.h>
#include "../src/ui/ui.c"

static uint16_t fb[360 * 640];

void ebook_platform_set_brightness(int level) { (void)level; }

static uint32_t flow_now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)((uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u);
}

static void flush(lv_display_t *d, const lv_area_t *a, uint8_t *data)
{
    (void)a; (void)data;
    lv_display_flush_ready(d);
}

static void render(lv_display_t *d, const char *dir, const char *name)
{
    char path[512];
    snprintf(path, sizeof(path), "%s/%s.raw", dir, name);
    lv_obj_invalidate(lv_screen_active());
    lv_refr_now(d);
    FILE *f = fopen(path, "wb");
    assert(f && fwrite(fb, 1, sizeof(fb), f) == sizeof(fb));
    fclose(f);
    printf("capture %s\n", path);
}

static void tap(ebook_ui_t *ui, hal_key_t key)
{
    hal_input_event_t ev = {.key = key, .pressed = true, .repeat = false};
    ebook_ui_handle_key(ui, &ev);
    ev.pressed = false;
    ebook_ui_handle_key(ui, &ev);
}

static void pump_until_ready(ebook_ui_t *ui, lv_display_t *d, uint32_t budget_ms)
{
    (void)d;
    uint32_t start = flow_now_ms();
    while (flow_now_ms() - start < budget_ms) {
        ebook_ui_tick(ui, flow_now_ms());
        lv_timer_handler();
        if (ui->view == VIEW_READER && !ui->page_pending)
            return;
        usleep(5000);
    }
    assert(!"render did not finish in budget");
}

static void pump_until_opened(ebook_ui_t *ui, lv_display_t *d, uint32_t budget_ms)
{
    (void)d;
    uint32_t start = flow_now_ms();
    while (flow_now_ms() - start < budget_ms) {
        ebook_ui_tick(ui, flow_now_ms());
        lv_timer_handler();
        if (!ui->open_pending)
            return;
        usleep(5000);
    }
    assert(!"book open did not finish in budget");
}

static void copy_file(const char *src, const char *dst)
{
    FILE *in = fopen(src, "rb");
    FILE *out = in ? fopen(dst, "wb") : NULL;
    assert(in && out);
    char buf[16384];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, in)) > 0)
        assert(fwrite(buf, 1, n, out) == n);
    fclose(in);
    fclose(out);
}

int main(int argc, char **argv)
{
    if (argc != 3) {
        fprintf(stderr, "usage: %s FONT OUTDIR\n", argv[0]);
        return 64;
    }
    setenv("EBOOK_FONT_PATH", argv[1], 1);
    lv_init();
    lv_tick_set_cb(flow_now_ms);
    ebook_platform_t p;
    memset(&p, 0, sizeof(p));
    p.width = 360;
    p.height = 640;
    p.display = lv_display_create(p.width, p.height);
    assert(p.display);
    lv_display_set_color_format(p.display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_flush_cb(p.display, flush);
    lv_display_set_buffers(p.display, fb, NULL, sizeof(fb), LV_DISPLAY_RENDER_MODE_DIRECT);

    ebook_ui_t *ui = ebook_ui_create(&p, NULL);
    assert(ui);
    assert(ui->browse_model.files.count == 1);
    assert(ui->view == VIEW_HOME && ui->tile == HOME_LIBRARY);
    ebook_ui_tick(ui, flow_now_ms());
    lv_timer_handler();
    render(p.display, argv[2], "ui-01-home");

    tap(ui, HAL_KEY_3);
    assert(ui->view == VIEW_LIBRARY && ui->selected == 0);
    ebook_ui_tick(ui, flow_now_ms());
    lv_timer_handler();
    render(p.display, argv[2], "ui-02-library");

    tap(ui, HAL_KEY_3); /* open the selected EPUB via the real engine */
    assert(ui->view == VIEW_READER && ui->open_pending && !ui->engine);
    assert(!ui->page_pending);
    ebook_ui_tick(ui, flow_now_ms());
    lv_timer_handler();
    render(p.display, argv[2], "ui-03-opening");
    pump_until_opened(ui, p.display, 60000);
    assert(ui->engine && !ui->open_pending);
    assert(ui->reader_pages > 100);
    printf("opened pages=%zu current=%zu pending=%d failed=%d\n",
           ui->reader_pages, ui->reader_current, (int)ui->page_pending, (int)ui->page_failed);
    /* The worker is asynchronous: the same-size loading placeholder is visible now. */
    assert(ui->page_pending);
    ebook_ui_tick(ui, flow_now_ms());
    lv_timer_handler();
    render(p.display, argv[2], "ui-03-loading");

    pump_until_ready(ui, p.display, 60000);
    assert(!ui->page_failed && ui->reader_current == 0);
    ebook_view_t saved_view = ui->view;
    size_t saved_selected = ui->selected;
    ui->view = VIEW_TOC;
    ui->selected = 0;
    refresh_picker(ui);
    char first_toc[256];
    assert(ebook_engine_toc_get(ui->engine, 0, first_toc, sizeof first_toc) == EBOOK_OK);
    assert(!strcmp(lv_label_get_text(ui->picker.text[0]), first_toc));
    assert(lv_obj_has_flag(ui->picker.tag[0], LV_OBJ_FLAG_HIDDEN));
    ui->view = VIEW_BOOKMARKS;
    ui->progress.bookmark_count = 1;
    snprintf(ui->progress.bookmarks[0].label, sizeof ui->progress.bookmarks[0].label,
             "%s", "Bookmark A");
    ui->selected = 0;
    refresh_picker(ui);
    assert(!strcmp(lv_label_get_text(ui->picker.text[0]), "Bookmark A"));
    assert(lv_obj_has_flag(ui->picker.tag[0], LV_OBJ_FLAG_HIDDEN));
    ui->progress.bookmark_count = 0;
    ui->view = saved_view;
    ui->selected = saved_selected;
    refresh_picker(ui);
    ebook_ui_tick(ui, flow_now_ms());
    lv_timer_handler();
    render(p.display, argv[2], "ui-04-reader");

    tap(ui, HAL_KEY_2);
    assert(ui->page_pending);
    pump_until_ready(ui, p.display, 60000);
    assert(!ui->page_failed && ui->reader_current == 1);
    ebook_ui_tick(ui, flow_now_ms());
    lv_timer_handler();
    render(p.display, argv[2], "ui-05-reader-next");
    uint32_t autosave_start = flow_now_ms();
    bool autosaved = false;
    while (flow_now_ms() - autosave_start < 4000) {
        ebook_ui_tick(ui, flow_now_ms());
        ebook_progress_t saved_progress;
        if (ebook_progress_load(EBOOK_DIR "/sample.epub", &saved_progress) &&
            saved_progress.valid && saved_progress.page == 1) {
            autosaved = true;
            break;
        }
        usleep(50000);
    }
    assert(autosaved);

    tap(ui, HAL_KEY_3);
    assert(ui->nav_mode == NAV_CONSOLE && !ui->popup.visible);
    assert(!lv_obj_has_flag(ui->nav_root, LV_OBJ_FLAG_HIDDEN));
    assert(ui->nav_focus == NAV_BTN_PROGRESS);
    char expected_page[64];
    snprintf(expected_page, sizeof expected_page, "第 %zu / %zu 页",
             ui->reader_current + 1, ui->reader_pages);
    assert(!strcmp(lv_label_get_text(ui->nav_current_page), expected_page));
    assert(!ui->nav_timeline.cursor_visible);
    ebook_ui_tick(ui, flow_now_ms());
    lv_timer_handler();
    render(p.display, argv[2], "ui-06-navigator");
    hal_input_event_t nav_repeat = {.key = HAL_KEY_2, .pressed = true, .repeat = true};
    ebook_ui_handle_key(ui, &nav_repeat);
    assert(ui->nav_focus == NAV_BTN_PROGRESS);
    tap(ui, HAL_KEY_2);
    assert(ui->nav_focus == NAV_BTN_TOC);
    tap(ui, HAL_KEY_1);
    assert(ui->nav_focus == NAV_BTN_PROGRESS);
    tap(ui, HAL_KEY_3);
    assert(ui->nav_mode == NAV_PROGRESS_EDIT);
    assert(ui->nav_timeline.cursor_visible);
    assert(ui->nav_preview_page == ui->reader_current);
    assert(!ui->page_pending);
    size_t preview_before = ui->nav_preview_page;
    size_t current_before = ui->reader_current;
    ebook_ui_tick(ui, flow_now_ms());
    lv_timer_handler();
    render(p.display, argv[2], "ui-07-progress-edit");
    hal_input_event_t hold = {.key = HAL_KEY_2, .pressed = true, .repeat = false};
    ebook_ui_handle_key(ui, &hold);
    uint32_t hold_start = flow_now_ms();
    while (flow_now_ms() - hold_start < 500) {
        ebook_ui_tick(ui, flow_now_ms());
        usleep(10000);
    }
    ebook_ui_tick(ui, flow_now_ms());
    assert(ui->nav_preview_page > preview_before);
    assert(!ui->page_pending && ui->reader_current == current_before);
    size_t preview_after_repeat = ui->nav_preview_page;
    while (flow_now_ms() - hold_start < 1000) {
        ebook_ui_tick(ui, flow_now_ms());
        usleep(10000);
    }
    ebook_ui_tick(ui, flow_now_ms());
    assert(ui->nav_preview_page > preview_after_repeat);
    assert(!ui->page_pending);
    hold.pressed = false;
    ebook_ui_handle_key(ui, &hold);
    size_t preview_target = ui->nav_preview_page;
    assert(ui->page_pending);
    pump_until_ready(ui, p.display, 60000);
    assert(ui->nav_mode == NAV_PROGRESS_EDIT);
    assert(ui->reader_current == preview_target);
    ebook_ui_tick(ui, flow_now_ms());
    lv_timer_handler();
    render(p.display, argv[2], "ui-08-progress-applied");
    tap(ui, HAL_KEY_3);
    assert(ui->nav_mode == NAV_CONSOLE && !ui->nav_timeline.cursor_visible);
    tap(ui, HAL_KEY_2);
    tap(ui, HAL_KEY_2);
    tap(ui, HAL_KEY_2);
    assert(ui->nav_focus == NAV_BTN_IMAGE);
    tap(ui, HAL_KEY_3);
    assert(ui->view == VIEW_READER && ui->nav_mode == NAV_CONSOLE);
    if (ebook_engine_page_image_count(ui->engine) == 0) {
        assert(!lv_obj_has_flag(ui->reader_toast, LV_OBJ_FLAG_HIDDEN));
        assert(strstr(lv_label_get_text(ui->reader_toast_label), "图片") != NULL);
    } else {
        assert(ui->popup.visible && ui->popup.tag == POPUP_IMAGE_LIST);
        tap(ui, HAL_KEY_4);
        assert(!ui->popup.visible && ui->nav_mode == NAV_CONSOLE);
    }
    ebook_ui_tick(ui, flow_now_ms());
    lv_timer_handler();
    render(p.display, argv[2], "ui-09-image-hint");
    tap(ui, HAL_KEY_4);
    assert(ui->nav_mode == NAV_HIDDEN && ui->view == VIEW_READER);

    hal_input_event_t enter_hold = {.key = HAL_KEY_3, .pressed = true, .repeat = false};
    ebook_ui_handle_key(ui, &enter_hold);
    uint32_t enter_start = flow_now_ms();
    while (flow_now_ms() - enter_start < 450) {
        ebook_ui_tick(ui, flow_now_ms());
        usleep(10000);
    }
    assert(ui->popup.visible && ui->popup.tag == POPUP_QUICK);
    enter_hold.pressed = false;
    ebook_ui_handle_key(ui, &enter_hold);
    assert(ui->popup.visible);
    tap(ui, HAL_KEY_3); /* quick menu: add bookmark */
    assert(ui->progress.bookmark_count == 1 && !ui->popup.visible);
    assert(ui->view == VIEW_READER && ui->nav_mode == NAV_HIDDEN);

    /* Directory button: TOC list then back to clean reader. */
    tap(ui, HAL_KEY_3);
    tap(ui, HAL_KEY_2);
    assert(ui->nav_focus == NAV_BTN_TOC);
    tap(ui, HAL_KEY_3);
    assert(ui->view == VIEW_TOC && ui->nav_mode == NAV_HIDDEN);
    tap(ui, HAL_KEY_4);
    assert(ui->view == VIEW_READER && ui->nav_mode == NAV_HIDDEN);

    /* Bookmarks button. */
    tap(ui, HAL_KEY_3);
    tap(ui, HAL_KEY_2);
    tap(ui, HAL_KEY_2);
    assert(ui->nav_focus == NAV_BTN_BOOKMARKS);
    tap(ui, HAL_KEY_3);
    assert(ui->view == VIEW_BOOKMARKS && ui->nav_mode == NAV_HIDDEN);
    tap(ui, HAL_KEY_4);
    assert(ui->view == VIEW_READER && ui->nav_mode == NAV_HIDDEN);

    /* Settings button. */
    tap(ui, HAL_KEY_3);
    for (int i = 0; i < 4; ++i)
        tap(ui, HAL_KEY_2);
    assert(ui->nav_focus == NAV_BTN_SETTINGS);
    tap(ui, HAL_KEY_3);
    assert(ui->view == VIEW_SETTINGS && ui->nav_mode == NAV_HIDDEN);
    tap(ui, HAL_KEY_4);
    assert(ui->view == VIEW_READER && ui->nav_mode == NAV_HIDDEN);

    /* Details button. */
    tap(ui, HAL_KEY_3);
    for (int i = 0; i < 5; ++i)
        tap(ui, HAL_KEY_2);
    assert(ui->nav_focus == NAV_BTN_DETAILS);
    tap(ui, HAL_KEY_3);
    assert(ui->details.visible && ui->view == VIEW_READER &&
           ui->nav_mode == NAV_HIDDEN);
    epass_details_close(&ui->details);
    assert(!ui->details.visible);

    tap(ui, HAL_KEY_4);
    assert(ui->engine == NULL && ui->view == VIEW_LIBRARY);
    tap(ui, HAL_KEY_4);
    assert(ui->view == VIEW_HOME);
    assert(ui->recent.count == 1);
    ui->view = VIEW_RECENT;
    ui->selected = 0;
    refresh_picker(ui);
    assert(!strcmp(lv_label_get_text(ui->picker.text[0]), "sample"));
    assert(lv_obj_has_flag(ui->picker.tag[0], LV_OBJ_FLAG_HIDDEN));
    ui->view = VIEW_SETTINGS;
    ui->selected = 0;
    refresh_picker(ui);
    assert(!strcmp(lv_label_get_text(ui->picker.text[0]), setting_name(ui, 0)));
    assert(lv_obj_has_flag(ui->picker.tag[0], LV_OBJ_FLAG_HIDDEN));
    show_home(ui);
    tap(ui, HAL_KEY_4);
    assert(ui->should_exit);

    ebook_ui_destroy(ui);

    /* Nested directory browsing uses the same catalog-indexed rows. */
    assert(mkdir(EBOOK_DIR "/sub", 0700) == 0);
    char src[PATH_MAX], dst[PATH_MAX];
    snprintf(src, sizeof src, "%s/sample.epub", EBOOK_DIR);
    snprintf(dst, sizeof dst, "%s/sub/nested.epub", EBOOK_DIR);
    copy_file(src, dst);
    ui = ebook_ui_create(&p, NULL);
    assert(ui);
    assert(ui->browse_model.files.count == 2);
    size_t dir_row = SIZE_MAX;
    for (size_t i = 0; i < ui->browse_model.files.count; ++i) {
        if (ui->browse_model.dir_flags && ui->browse_model.dir_flags[i] && !strcmp(ui->browse_model.files.names[i], "sub/")) {
            dir_row = i;
            break;
        }
    }
    assert(dir_row != SIZE_MAX);
    tap(ui, HAL_KEY_3); /* home tile: 书架 */
    assert(ui->view == VIEW_LIBRARY && ui->selected == dir_row);
    assert(!strcmp(lv_label_get_text(ui->picker.status), ""));
    assert(!strcmp(lv_label_get_text(ui->picker.tag[dir_row]), "[目录]"));
    assert(!strcmp(lv_label_get_text(ui->picker.text[dir_row]), "sub"));
    size_t before_repeat = ui->selected;
    hal_input_event_t repeat = {.key = HAL_KEY_2, .pressed = true, .repeat = true};
    ebook_ui_handle_key(ui, &repeat);
    assert(ui->selected == (before_repeat + 3) % ui->browse_model.files.count);
    ui->selected = dir_row;
    refresh_picker(ui);
    open_directory_details(ui);
    assert(ui->details.visible);
    epass_details_close(&ui->details);
    assert(!ui->details.visible);
    tap(ui, HAL_KEY_3); /* enter sub/ */
    assert(!strcmp(ui->browse_model.browse_dir, "sub") && ui->browse_model.files.count == 1 &&
           ui->browse_model.dir_flags && !ui->browse_model.dir_flags[0] &&
           !strcmp(ui->browse_model.files.names[0], "sub/nested.epub"));
    assert(!strcmp(lv_label_get_text(ui->picker.text[0]), "nested.epub"));
    assert(lv_obj_has_flag(ui->picker.tag[0], LV_OBJ_FLAG_HIDDEN));
    tap(ui, HAL_KEY_3);
    assert(ui->view == VIEW_READER && ui->open_pending && !ui->engine);
    assert(!strcmp(ui->book_id.name, "sub/nested.epub"));
    pump_until_opened(ui, p.display, 60000);
    assert(ui->engine && ui->page_pending);
    pump_until_ready(ui, p.display, 60000);
    assert(!ui->page_failed);
    tap(ui, HAL_KEY_4);
    assert(ui->view == VIEW_LIBRARY && !strcmp(ui->browse_model.browse_dir, "sub"));
    tap(ui, HAL_KEY_4);
    assert(ui->view == VIEW_LIBRARY && ui->browse_model.browse_dir[0] == 0 && ui->selected == dir_row);
    tap(ui, HAL_KEY_4);
    assert(ui->view == VIEW_HOME);
    ebook_ui_destroy(ui);

    /* Back during async open: finish the open, then return without leak. */
    snprintf(dst, sizeof dst, "%s/cancel.epub", EBOOK_DIR);
    copy_file(src, dst);
    snprintf(dst, sizeof dst, "%s/cancel2.epub", EBOOK_DIR);
    copy_file(src, dst);
    ui = ebook_ui_create(&p, NULL);
    assert(ui && ui->browse_model.files.count == 4);
    tap(ui, HAL_KEY_3);
    size_t cancel_row = SIZE_MAX;
    for (size_t i = 0; i < ui->browse_model.files.count; ++i)
        if (!ui->browse_model.dir_flags[i] && !strcmp(ui->browse_model.files.names[i], "cancel.epub"))
            cancel_row = i;
    assert(cancel_row != SIZE_MAX);
    ui->selected = cancel_row;
    tap(ui, HAL_KEY_3);
    assert(ui->view == VIEW_READER && ui->open_pending && !ui->engine);
    tap(ui, HAL_KEY_4);
    assert(ui->leave_after_render);
    pump_until_opened(ui, p.display, 60000);
    assert(!ui->open_pending && !ui->engine && ui->view == VIEW_LIBRARY);
    ebook_ui_destroy(ui);

    /* Destroying the UI while an open job is in flight must join the worker. */
    ui = ebook_ui_create(&p, NULL);
    assert(ui);
    tap(ui, HAL_KEY_3);
    size_t cancel2_row = SIZE_MAX;
    for (size_t i = 0; i < ui->browse_model.files.count; ++i)
        if (!ui->browse_model.dir_flags[i] && !strcmp(ui->browse_model.files.names[i], "cancel2.epub"))
            cancel2_row = i;
    assert(cancel2_row != SIZE_MAX);
    ui->selected = cancel2_row;
    tap(ui, HAL_KEY_3);
    assert(ui->open_pending && !ui->engine);
    ebook_ui_destroy(ui);

    /* Image slot: one page with three images -> shared list -> original viewer. */
#ifndef EBOOK_IMAGE_SRC
#define EBOOK_IMAGE_SRC EBOOK_DIR "/image_multi.epub"
#endif
    snprintf(dst, sizeof dst, "%s/image_multi.epub", EBOOK_DIR);
    copy_file(EBOOK_IMAGE_SRC, dst);
    ui = ebook_ui_create(&p, dst);
    assert(ui);
    pump_until_opened(ui, p.display, 60000);
    pump_until_ready(ui, p.display, 60000);
    assert(ui->engine && !ui->page_failed);
    tap(ui, HAL_KEY_3);
    assert(ui->nav_mode == NAV_CONSOLE);
    for (int i = 0; i < 3; ++i)
        tap(ui, HAL_KEY_2);
    assert(ui->nav_focus == NAV_BTN_IMAGE);
    tap(ui, HAL_KEY_3);
    assert(ui->popup.visible && ui->popup.tag == POPUP_IMAGE_LIST);
    assert(ui->popup.count == 3);
    tap(ui, HAL_KEY_2);
    assert(ui->popup.selected == 1);
    tap(ui, HAL_KEY_3);
    assert(ui->image_view_open && ui->nav_mode == NAV_HIDDEN);
    assert(!ui->popup.visible);
    assert(!lv_obj_has_flag(ui->image_view_root, LV_OBJ_FLAG_HIDDEN));
    assert(ui->image_view_pixels != NULL);
    assert(ui->image_view_pixels[0] == 0);
    assert(ui->image_view_pixels[(size_t)320 * ui->width + ui->width / 2] != 0);
    ebook_ui_tick(ui, flow_now_ms());
    lv_timer_handler();
    render(p.display, argv[2], "ui-10-image-viewer");
    tap(ui, HAL_KEY_4);
    assert(!ui->image_view_open && ui->view == VIEW_READER &&
           ui->nav_mode == NAV_HIDDEN);
    ebook_ui_destroy(ui);

    /* Async style: commit returns immediately; worker relayouts and the
     * following page render restores the exact location. */
    ui = ebook_ui_create(&p, NULL);
    assert(ui);
    ui->prefs.resume = EBOOK_RESUME_NEVER;
    open_book_now(ui, EBOOK_DIR "/sample.epub", VIEW_HOME, 0, false, false);
    pump_until_opened(ui, p.display, 60000);
    pump_until_ready(ui, p.display, 60000);
    assert(ui->engine && !ui->page_failed);
    char location_before[EBOOK_ENGINE_LOCATION_MAX] = "";
    assert(ebook_engine_get_location(ui->engine, location_before,
                                     sizeof location_before) == EBOOK_OK);
    int old_font = ui->prefs.font_index;
    int new_font = (old_font + 1) % EBOOK_FONT_CHOICE_COUNT;
    ui->view = VIEW_SETTINGS;
    ui->settings_return = VIEW_READER;
    uint32_t style_commit_start = flow_now_ms();
    commit_setting(ui, SET_FONT, new_font);
    uint32_t style_commit_ms = flow_now_ms() - style_commit_start;
    printf("async style commit returned in %u ms\n", style_commit_ms);
    assert(style_commit_ms < 500u);
    assert(ui->prefs.font_index == new_font);
    assert(ui->page_pending);
    assert(strstr(lv_label_get_text(ui->placeholder_label), "正在应用版式") != NULL);
    show_reader(ui);
    ebook_ui_tick(ui, flow_now_ms());
    lv_timer_handler();
    render(p.display, argv[2], "ui-11-style-loading");
    pump_until_ready(ui, p.display, 120000);
    assert(ui->engine && !ui->page_pending && !ui->page_failed);
    char location_after[EBOOK_ENGINE_LOCATION_MAX] = "";
    assert(ebook_engine_get_location(ui->engine, location_after,
                                     sizeof location_after) == EBOOK_OK);
    assert(!strcmp(location_before, location_after));
    ebook_ui_tick(ui, flow_now_ms());
    lv_timer_handler();
    render(p.display, argv[2], "ui-12-style-done");

    /* Failure path: worker must roll back the old style and render that page. */
    ebook_style_t rollback_style = make_style(ui);
    ui->prefs.font_index = (uint8_t)((ui->prefs.font_index + 1) % EBOOK_FONT_CHOICE_COUNT);
    int saved_reader_w = ui->reader_w;
    ui->reader_w = 0; /* invalid new style -> engine set_style fails */
    assert(request_reader_style(ui, &rollback_style));
    ui->reader_w = saved_reader_w;
    assert(ui->page_pending);
    pump_until_ready(ui, p.display, 120000);
    assert(ui->engine && !ui->page_pending && !ui->page_failed);
    char location_rollback[EBOOK_ENGINE_LOCATION_MAX] = "";
    assert(ebook_engine_get_location(ui->engine, location_rollback,
                                     sizeof location_rollback) == EBOOK_OK);
    assert(!strcmp(location_before, location_rollback));
    ebook_ui_destroy(ui);
    lv_deinit();
    printf("EBOOK FLOW PASS\n");
    return 0;
}
