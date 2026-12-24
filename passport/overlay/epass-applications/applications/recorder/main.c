#include "epass_audio_focus.h"
#include "recorder.h"
#include "platform.h"
#include "epass_key_indicator.h"
#include "epass_dialogs.h"
#include "epass_editor.h"
#include "epass_volume_overlay.h"
#include "epass_widgets.h"
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static epass_volume_overlay_t volume_ui;
static epass_popup_menu_t clip_menu_ui;
static unsigned playback_marks[128], playback_mark_count, marker_focus;
static epass_adjust_t marker_hold;
enum { MARKER_MENU_TAG=7, MARKER_EDIT_TAG=8 };
static bool marker_enter_down;
static uint32_t marker_enter_at;
static epass_confirm_t confirm_ui;
static epass_details_t details_ui;
static const lv_font_t *fonts[4];
static lv_obj_t *dialog, *dialog_title, *dialog_value, *dialog_desc;
static unsigned volume_get(void *unused)
{
    (void)unused;
    return volume;
}
static void volume_set(void *unused, unsigned percent)
{
    (void)unused;
    volume = percent;
    lv_obj_invalidate(lv_screen_active());
}
static void shared_ui_init(void)
{
    int w = lv_display_get_horizontal_resolution(NULL);
    int h = lv_display_get_vertical_resolution(NULL);
    epass_volume_overlay_init(&volume_ui, volume_get, volume_set, NULL);
    epass_volume_overlay_place(&volume_ui, h * 178 / 640);
    epass_popup_menu_init(&clip_menu_ui, w, h, fonts[1], fonts[0]);
    epass_confirm_init(&confirm_ui, w, h, fonts[1], fonts[0]);
    epass_details_init(&details_ui, w, h, fonts[2], fonts[0]);
}

static epass_editor_t editor;
static int edit_id;
static Meter saved_view;
static epass_key_indicator_t indicator;
#ifndef FONT_BODY_PATH
#define FONT_BODY_PATH "/usr/share/fonts/epass/SourceHanSansSC-Regular.otf"
#endif
#define PANEL_POWER "/sys/class/backlight/backlight/bl_power"
enum Page {
    HOME,
    MONITOR,
    COUNTDOWN,
    LIVE,
    SETTINGS,
    PROCESSING,
    MORE,
    LIBRARY,
    PLAYBACK,
    RESULT,
    CLIP_MENU,
    CLIP_INFO,
    CLIP_RENAME,
    DELETE_CLIP,
    DISCARD,
    ERROR_PAGE
};
enum { PROCESS_ITEM = OPTION_COUNT, MORE_ITEM, RESET_ITEM };
enum {
    BG = 0x181818,
    WHITE = 0xf5f6f7,
    BLUE = 0x62a0ea,
    LIGHT = 0x9bc8ff,
    GRAY = 0xa6abae,
    RED = 0xff6268
};
static iv_platform_t platform;
static volatile sig_atomic_t exiting;
#ifndef EPASS_SONIX_PATH
#define EPASS_SONIX_PATH "/app/sonix_music-v23/sonix_music-v23"
#endif
static bool route_playback;
static char handoff_recording[192], self_executable[512];
static Settings settings;
static unsigned recovered_count;
static Clip *clips, chosen;
enum { PAUSE_KEY, RECORD_KEY, SETTINGS_KEY };
static bool from_monitor;
static int home_row;
static int clip_count, selection, library_row;
static enum Page page, return_page;
static const char *error_text;
static bool overlay, asleep, ignore_release;
static uint32_t last_key, deadline;
static uint32_t power_check;
static Meter view;
static unsigned free_seconds, low_count;
static uint32_t protect_at, note_at;
static char mark_note[64];
static char rename_buf[48];
static char rename_err[48];
static const char *const rename_keys = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
static lv_obj_t *screen;
static int width(int x) { return x * platform.width / 360; }
static int height(int y) { return y * platform.height / 640; }
static void stop_signal(int sig)
{
    (void)sig;
    exiting = 1;
}

static bool set_light(int level)
{
    FILE *f = fopen(PANEL_POWER, "w");
    if (!f)
        return false;
    fprintf(f, "%d\n", level);
    return fclose(f) == 0;
}

static void wake(void)
{
    if (asleep && set_light(0))
        asleep = false;
}

static void power_tick(void)
{
    int timeout = seconds[settings.value[DARK]];
    if (page != LIVE || !timeout || overlay || paused) {
        wake();
        return;
    }
    if (asleep && lv_tick_elaps(power_check) < 250)
        return;
    if (!asleep && lv_tick_elaps(last_key) < (unsigned)timeout * 1000)
        return;
    power_check = lv_tick_get();
    FILE *f = fopen(PANEL_POWER, "r");
    int power;
    if (!f || fscanf(f, "%d", &power) != 1) {
        if (f) fclose(f);
        last_key = power_check;
        return;
    }
    fclose(f);
    if (asleep) {
        if (power == 0) {
            asleep = false;
            last_key = power_check;
        }
    } else {
        last_key = power_check;
        if (power == 0)
            asleep = set_light(4);
    }
}

static const int main_items[] = {MODE,  RATE, GAIN,      PROCESS_ITEM,
                                 TIMER, DARK, MORE_ITEM, RESET_ITEM};
static const int process_items[] = {CHANNEL, FILTER, AGC, LIMIT};
static const int more_items[] = {SPLIT, DELAY, PREROLL};
static const char *names[] = {"录音模式", "采样率",   "录音增益", "输入声道", "高通滤波",
                              "自动增益", "峰值限制", "定时停止", "自动息屏", "录音分段",
                              "启动延时", "预录时长", "音频处理", "更多设置", "恢复默认设置"};
static const char *choices[][5] = {[MODE] = {"原声", "人声", "会议", "自定义"},
                                   [RATE] = {"48 kHz", "44.1 kHz", "32 kHz", "16 kHz"},
                                   [CHANNEL] = {"左路", "右路", "双路平均"},
                                   [FILTER] = {"关闭", "80 Hz", "120 Hz", "180 Hz"},
                                   [AGC] = {"关闭", "轻度", "标准"},
                                   [LIMIT] = {"关闭", "开启"},
                                   [TIMER] = {"关闭", "5 分钟", "15 分钟", "30 分钟", "60 分钟"},
                                   [DARK] = {"关闭", "15 秒", "30 秒", "60 秒"},
                                   [SPLIT] = {"关闭", "10 分钟", "30 分钟", "60 分钟"},
                                   [DELAY] = {"关闭", "3 秒", "5 秒", "10 秒"},
                                   [PREROLL] = {"关闭", "1 秒", "3 秒", "5 秒"}};
static const int delays[] = {0, 3, 5, 10};
static const int *items(void)
{
    if (page == PROCESSING)
        return process_items;
    if (page == MORE)
        return more_items;
    return main_items;
}

static int rows(void)
{
    switch (page) {
    case MONITOR:
    case LIVE:
    case HOME:
        return 3;
    case SETTINGS:
        return 8;
    case PROCESSING:
        return 4;
    case MORE:
        return 3;
    case LIBRARY:
        return clip_count;
    case RESULT:
        return 3;
    case CLIP_MENU:
        return 5;
    case CLIP_INFO:
        return 1;
    case CLIP_RENAME:
        return 40;
    case PLAYBACK:
        return 0;
    case DELETE_CLIP:
    case DISCARD:
        return 2;
    default:
        return 0;
    }
}

static void go(enum Page next)
{
    epass_adjust_cancel(&editor.hold);
    epass_key_indicator_clear(&indicator);
    epass_volume_overlay_hide(&volume_ui);
    epass_popup_menu_close(&clip_menu_ui);
    epass_confirm_close(&confirm_ui);
    epass_details_close(&details_ui);
    if (dialog)
        lv_obj_add_flag(dialog, LV_OBJ_FLAG_HIDDEN);
    page = next;
    selection = next == MONITOR || next == LIVE || next == PLAYBACK ? RECORD_KEY : 0;
    overlay = false;
    last_key = lv_tick_get();
    lv_obj_invalidate(screen);
}

static void problem(const char *text)
{
    error_text = text;
    go(ERROR_PAGE);
}

static void home(void)
{
    stop_audio(false);
    prime_audio(settings);
    go(HOME);
    selection = home_row;
}

static void monitor(void)
{
    go(MONITOR);
    free_seconds = remaining(rates[settings.value[RATE]]);
    start_audio(PREVIEW, settings, (Clip){0});
}

static void library(void)
{
    stop_audio(false);
    go(LIBRARY);
    clip_count = list_files(&clips);
    if (library_row >= clip_count)
        library_row = clip_count ? clip_count - 1 : 0;
    selection = library_row;
}

static void start_record(void)
{
    free_seconds = remaining(rates[settings.value[RATE]]);
    if (!free_seconds) {
        stop_audio(false);
        problem(storage_last_error());
        return;
    }
    low_count = 0;
    protect_at = lv_tick_get();
    mark_note[0] = 0;
    go(LIVE);
    start_audio(RECORD, settings, (Clip){0});
}

static void request_record(void)
{
    if (settings.value[DELAY]) {
        stop_audio(false);
        go(COUNTDOWN);
        deadline = lv_tick_get() + 1000 * delays[settings.value[DELAY]];
    } else
        start_record();
}

static void finish(bool drop)
{
    stop_audio(drop);
    wake();
    Meter result = snapshot();
    if (result.error) {
        problem(result.error);
        return;
    }
    if (drop || !result.samples) {
        home();
        return;
    }
    chosen = (Clip){.id = result.id};
    snprintf(chosen.name, sizeof chosen.name, "REC_%04u.wav", result.id);
    FILE *f = open_clip(&chosen);
    if (!f) {
        problem("未找到保存的录音");
        return;
    }
    fclose(f);
    saved_view = result;
    go(RESULT);
}

static void play(void)
{
    if (route_playback) {
        char name[64];
        clip_display_name(&chosen,name,sizeof name);
        int n=snprintf(handoff_recording,sizeof handoff_recording,REC_DIR "/%s",name);
        if (n>0 && (size_t)n<sizeof handoff_recording && !access(handoff_recording,R_OK)) {
            shutdown_audio();
            int lease = epass_audio_acquire();
            if (lease < 0) {
                handoff_recording[0] = 0;
                problem("音频设备被占用");
                return;
            }
            epass_audio_release(&lease);
            exiting=1;
            return;
        }
        handoff_recording[0]=0;
    }
    playback_mark_count=read_clip_marks(&chosen,playback_marks,128);
    epass_adjust_cancel(&marker_hold);
    go(PLAYBACK);
    start_audio(PLAY, settings, chosen);
}

static const char *descriptions[] = {
    "选择原声、人声或会议预设",   "采样率越高，占用空间越大", "调整麦克风的数字增益",
    "选择单声道录音的信号来源",   "减弱风噪和低频振动",       "自动调整录音电平，锁定手动增益",
    "减轻突发大音量造成的失真",   "按实际录制时长自动保存",   "息屏后首次按键只唤醒屏幕",
    "按时长自动拆分录音文件",     "开始录音前倒计时",         "保留预览中的声音，延时录音除外",
    "声道、滤波、自动增益和限幅", "分段、延时和预录时长",     "恢复人声预设和默认选项"};
static bool automatic(void) { return settings.value[AGC] != 0; }
static void refresh_dialog(void)
{
    if (!dialog)
        epass_setting_dialog_init(platform.width, platform.height, fonts[1], fonts[0], &dialog,
                                  &dialog_title, &dialog_value, &dialog_desc);
    lv_label_set_text(dialog_title, names[edit_id]);
    lv_label_set_text(dialog_desc, descriptions[edit_id]);
    char value[64];
    if (edit_id == GAIN)
        snprintf(value, sizeof value, "<  %+d dB  >", editor.value - 12);
    else
        snprintf(value, sizeof value, "<  %s  >", choices[edit_id][editor.value]);
    lv_label_set_text(dialog_value, value);
    lv_obj_remove_flag(dialog, LV_OBJ_FLAG_HIDDEN);
    lv_obj_update_layout(dialog);
    lv_obj_center(dialog);
    lv_obj_move_foreground(dialog);
}
static void edit_open(int id)
{
    if (id == GAIN && automatic())
        return;
    edit_id = id;
    epass_editor_begin(&editor, 0, counts[id] - 1, settings.value[id],
                       id == GAIN        ? EPASS_EDIT_ACCELERATE
                       : counts[id] >= 5 ? EPASS_EDIT_REPEAT
                                         : EPASS_EDIT_CHOICE);
    overlay = true;
    refresh_dialog();
}
static void edit_step(int delta, bool clamp)
{
    if (epass_editor_step(&editor, delta, clamp) == EPASS_EDIT_CHANGED)
        refresh_dialog();
}
static void edit_close(bool save)
{
    epass_adjust_cancel(&editor.hold);
    overlay = false;
    lv_obj_add_flag(dialog, LV_OBJ_FLAG_HIDDEN);
    lv_obj_invalidate(screen);
    int *v = settings.value;
    if (!save || (edit_id == GAIN && automatic()) || v[edit_id] == editor.value)
        return;
    v[edit_id] = editor.value;
    if (edit_id == MODE && editor.value != 3)
        memcpy(v, presets[editor.value].value, (LIMIT + 1) * sizeof(int));
    else if (edit_id > MODE && edit_id <= LIMIT)
        v[MODE] = 3;
    gain_db = automatic() ? 0 : v[GAIN] - 12;
    if (page != LIVE)
        save_settings(&settings);
}
static void edit_event(const hal_input_event_t *e)
{
    epass_edit_result_t action = epass_editor_event(&editor, e, lv_tick_get());
    if (action == EPASS_EDIT_CHANGED)
        refresh_dialog();
    else if (action == EPASS_EDIT_SAVE || action == EPASS_EDIT_CANCEL)
        edit_close(action == EPASS_EDIT_SAVE);
}

static void handle_settings(int k)
{
    if (k == 3) {
        if (page == SETTINGS) {
            save_settings(&settings);
            if (from_monitor)
                monitor();
            else
                home();
        } else {
            int row = page == MORE ? 6 : 3;
            go(SETTINGS);
            selection = row;
        }
        return;
    }
    if (k != 2)
        return;
    int item = items()[selection];
    if (item == PROCESS_ITEM)
        go(PROCESSING);
    else if (item == MORE_ITEM)
        go(MORE);
    else if (item == RESET_ITEM) {
        settings = presets[1];
        save_settings(&settings);
    } else
        edit_open(item);
}

static bool modal_open(void)
{
    return overlay || volume_ui.visible || clip_menu_ui.visible ||
           confirm_ui.visible || details_ui.visible;
}

static bool volume_allowed(void)
{
    return !modal_open() &&
           (page == HOME || page == LIBRARY || page == MONITOR || page == LIVE ||
            page == PLAYBACK || page == SETTINGS || page == PROCESSING || page == MORE);
}

static bool hold_allowed(int k)
{
    if (k < 2)
        return overlay || rows() || page == PLAYBACK;
    if (k == 2)
        return !modal_open() &&
               ((page == HOME && !selection) ||
                ((page == MONITOR || page == LIVE) && !automatic()) ||
                (page == LIVE && selection == RECORD_KEY) || page == PLAYBACK ||
                (page == LIBRARY && clip_count > 0) || page == CLIP_RENAME);
    if (k == 3)
        return volume_allowed();
    return false;
}

static void duration(char *s, unsigned sec);

static void open_clip_menu_popup(void)
{
    static const char *const opts[] = {"试听录音", "文件详情", "重命名", "删除录音", "返回"};
    char name[64], clock[32], info[96];
    clip_display_name(&chosen, name, sizeof name);
    duration(clock, chosen.rate ? chosen.samples / chosen.rate : 0);
    snprintf(info, sizeof info, "%s  ·  %u KB  ·  %u 标记",
             clock, (chosen.samples * 2 + 44) / 1024, chosen.marks);
    epass_key_indicator_clear(&indicator);
    epass_popup_menu_open(&clip_menu_ui, name, info, opts, 5, 0, (1 << 3), 0);
}

static void open_delete_confirm_popup(void)
{
    char name[64], clock[32], info[128];
    clip_display_name(&chosen, name, sizeof name);
    duration(clock, chosen.rate ? chosen.samples / chosen.rate : 0);
    snprintf(info, sizeof info, "%s · %s · %u KB", name, clock, (chosen.samples * 2 + 44) / 1024);
    epass_key_indicator_clear(&indicator);
    epass_confirm_open(&confirm_ui, "删除这段录音？", info, "取消", "确认删除", true, 0, 1);
}

static void open_clip_rename_page(void)
{
    char cur[64];
    clip_display_name(&chosen, cur, sizeof cur);
    char *dot = strrchr(cur, '.');
    size_t slen = dot ? (size_t)(dot - cur) : strlen(cur);
    bool ascii = slen > 0 && slen < sizeof rename_buf;
    for (size_t i = 0; ascii && i < slen; ++i) {
        unsigned char ch = (unsigned char)cur[i];
        if (!((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') ||
              (ch >= '0' && ch <= '9') || ch == '_' || ch == '-'))
            ascii = false;
    }
    if (ascii)
        snprintf(rename_buf, sizeof rename_buf, "%.*s", (int)slen, cur);
    else
        rename_buf[0] = '\0';
    rename_err[0] = '\0';
    go(CLIP_RENAME);
}

static void open_clip_info_details(void)
{
    chosen.marks = count_clip_marks(&chosen);
    char name[64], clock[32], text[512];
    clip_display_name(&chosen, name, sizeof name);
    duration(clock, chosen.rate ? chosen.samples / chosen.rate : 0);
    unsigned bytes = chosen.samples * 2u + 44u;
    snprintf(text, sizeof text,
             "文件名:  %s\n"
             "时长:  %s\n"
             "采样率:  %u Hz\n"
             "格式:  16 bit 单声道 PCM (WAV)\n"
             "文件大小:  %u 字节 (%.2f MB)\n"
             "时间标记:  %u 个\n"
             "文件路径:  " REC_DIR "/%s",
             name, clock, chosen.rate, bytes, (double)bytes / 1048576.0, chosen.marks, name);
    epass_key_indicator_clear(&indicator);
    epass_details_open(&details_ui, "录音详情", text);
}

static void handle_clip_menu_result(epass_dialog_result_t res)
{
    if (res < EPASS_DIALOG_ITEM_BASE)
        return;
    int idx = (int)res - EPASS_DIALOG_ITEM_BASE;
    if (idx == 0) {
        return_page = LIBRARY;
        play();
    } else if (idx == 1) {
        open_clip_info_details();
    } else if (idx == 2) {
        open_clip_rename_page();
    } else if (idx == 3) {
        return_page = LIBRARY;
        open_delete_confirm_popup();
    }
}

static void handle_confirm_result(epass_dialog_result_t res)
{
    if (res != EPASS_DIALOG_CONFIRM)
        return;
    if (confirm_ui.tag == 1) {
        if (!delete_clip_file(&chosen))
            problem("删除失败");
        else
            library();
    } else if (confirm_ui.tag == 2) {
        finish(true);
    }
}

static void marker_menu_refresh(void)
{
    unsigned start=marker_focus/3*3;
    unsigned n=playback_mark_count-start;
    if (n>3) n=3;
    char labels[EPASS_POPUP_MAX_ITEMS][52], subtitle[48];
    const char *options[EPASS_POPUP_MAX_ITEMS];
    for (unsigned i=0;i<n;i++) {
        unsigned ms=playback_marks[start+i];
        snprintf(labels[i],sizeof labels[i],"%02u    %02u:%02u.%02u",
                 start+i+1,ms/60000,ms/1000%60,ms/10%100);
        options[i]=labels[i];
    }
    snprintf(subtitle,sizeof subtitle,"%u / %u",marker_focus+1,playback_mark_count);
    epass_popup_menu_open(&clip_menu_ui,"跳转到标记",subtitle,options,n,marker_focus-start,0,MARKER_MENU_TAG);
    lv_obj_align(clip_menu_ui.card,LV_ALIGN_TOP_MID,0,lv_display_get_vertical_resolution(NULL)*52/640);
    lv_obj_invalidate(screen);
}

static void marker_menu_move(int dir)
{
    if (!playback_mark_count) return;
    marker_focus=(unsigned)(((int)marker_focus+dir+(int)playback_mark_count)%(int)playback_mark_count);
    marker_menu_refresh();
}

static unsigned marker_play_ms(void)
{
    return view.rate ? (unsigned)((uint64_t)view.samples*1000/view.rate) : 0;
}

static void open_marker_edit(void)
{
    const char *opts[]={"添加当前位置标记","移动所选标记到当前位置","删除所选标记","返回"};
    const char *empty[]={"添加当前位置标记","返回"};
    epass_popup_menu_open(&clip_menu_ui,"编辑录音标记",NULL,
                          playback_mark_count ? opts : empty,playback_mark_count ? 4:2,
                          0,playback_mark_count ? 1<<2 : 0,MARKER_EDIT_TAG);
    lv_obj_align(clip_menu_ui.card,LV_ALIGN_TOP_MID,0,20);
}

static bool save_playback_marker(unsigned action)
{
    unsigned temp[128], n=playback_mark_count;
    memcpy(temp,playback_marks,n*sizeof *temp);
    if (action==2 && n) {
        memmove(temp+marker_focus,temp+marker_focus+1,(n-marker_focus-1)*sizeof *temp);
        --n;
    } else if (action<2) {
        unsigned ms=marker_play_ms();
        unsigned end=chosen.rate ? (unsigned)((uint64_t)chosen.samples*1000/chosen.rate) : 0;
        if (!ms || ms>=end || (action==0 && n>=98)) return false;
        if (action==1 && n) {
            memmove(temp+marker_focus,temp+marker_focus+1,(n-marker_focus-1)*sizeof *temp);
            --n;
        }
        unsigned i=0;
        while (i<n && temp[i]<ms) ++i;
        if (i<n && temp[i]==ms) return false;
        memmove(temp+i+1,temp+i,(n-i)*sizeof *temp);
        temp[i]=ms;++n;
    } else return false;
    if (!write_clip_cue(&chosen,temp,n)) return false;
    playback_mark_count=read_clip_marks(&chosen,playback_marks,128);
    chosen.marks=playback_mark_count;
    if (marker_focus>=playback_mark_count) marker_focus=playback_mark_count ? playback_mark_count-1 : 0;
    return true;
}

static void open_marker_menu(void)
{
    if (!playback_mark_count) {
        open_marker_edit();
        return;
    }
    unsigned ms=view.rate ? (unsigned)((uint64_t)view.samples*1000/view.rate) : 0;
    marker_focus=0;
    for (unsigned i=0;i<playback_mark_count;i++) {
        if (playback_marks[i]<=ms) marker_focus=i;
        else break;
    }
    epass_adjust_cancel(&marker_hold);
    marker_enter_down=false;
    marker_menu_refresh();
}

static void marker_menu_event(const hal_input_event_t *event)
{
    if (event->key==HAL_KEY_1 || event->key==HAL_KEY_2) {
        int dir=event->key==HAL_KEY_1 ? -1 : 1;
        if (event->pressed && !event->repeat) {
            epass_adjust_begin(&marker_hold,dir,lv_tick_get());
            marker_menu_move(dir);
        } else if (!event->pressed) epass_adjust_end(&marker_hold,dir,lv_tick_get());
        return;
    }
    if (event->key==HAL_KEY_3) {
        if (event->pressed && !event->repeat) {
            marker_enter_down=true;marker_enter_at=lv_tick_get();
        } else if (!event->pressed && marker_enter_down) {
            marker_enter_down=false;
            if (lv_tick_elaps(marker_enter_at)>=EPASS_KEY_HOLD_MS) {
                epass_adjust_cancel(&marker_hold);open_marker_edit();return;
            }
            jump_to_marker(playback_marks[marker_focus]);
            strcpy(mark_note,"跳转到标记");
            note_at=lv_tick_get();
            epass_adjust_cancel(&marker_hold);
            epass_popup_menu_close(&clip_menu_ui);
            lv_obj_invalidate(screen);
        }
    } else if (event->key==HAL_KEY_4 && event->pressed && !event->repeat) {
        marker_enter_down=false;
        epass_adjust_cancel(&marker_hold);
        epass_popup_menu_close(&clip_menu_ui);
        lv_obj_invalidate(screen);
    }
}

static void handle_key(int k, bool held)
{
    lv_obj_invalidate(screen);
    int direction = k == 0 ? -1 : 1;
    if (overlay) {
        if (k < 2)
            edit_step(direction, held);
        else
            edit_close(k == 2);
        return;
    }
    if (k == 3 && held) {
        if (volume_allowed()) {
            epass_key_indicator_clear(&indicator);
            epass_volume_overlay_show(&volume_ui);
        }
        return;
    }
    if (page == PLAYBACK && k < 2) {
        atomic_fetch_add(&seek_seconds, direction * 5);
        return;
    }
    if (held && page == LIVE && k == 2 && selection == RECORD_KEY) {
        unsigned num = mark_recording();
        if (num) snprintf(mark_note, sizeof mark_note, "已标记  %u", num);
        else strcpy(mark_note, "暂时无法添加标记");
        note_at = lv_tick_get();
        return;
    }
    if (held && page == PLAYBACK && k == 2) {
        open_marker_menu();
        return;
    }
    int n = rows();
    if (k < 2 && n) {
        do {
            selection = (selection + n + direction) % n;
        } while ((page == MONITOR && selection == PAUSE_KEY) ||
                 (page == LIVE && automatic() && selection == SETTINGS_KEY));
        return;
    }
    switch (page) {
    case HOME:
        if (k == 3)
            exiting = 1;
        else if (k == 2) {
            home_row = selection;
            if (selection == 1) {
                from_monitor = false;
                go(SETTINGS);
            } else if (selection == 2)
                library();
            else if (held)
                start_record();
            else
                monitor();
        }
        break;
    case MONITOR:
    case LIVE:
        if (k == 2) {
            if (held || (page == LIVE && selection == SETTINGS_KEY))
                edit_open(GAIN);
            else if (selection == SETTINGS_KEY) {
                stop_audio(false);
                from_monitor = true;
                go(SETTINGS);
            } else if (selection == PAUSE_KEY)
                paused = !paused;
            else if (page == MONITOR)
                request_record();
            else
                finish(false);
        } else if (k == 3) {
            if (page == LIVE)
                finish(false);
            else
                home();
        }
        break;
    case COUNTDOWN:
        if (k == 3)
            monitor();
        break;
    case DISCARD:
        if (k == 2 && selection == 1)
            finish(true);
        else if (k >= 2)
            go(LIVE);
        break;
    case SETTINGS:
    case PROCESSING:
    case MORE:
        handle_settings(k);
        break;
    case LIBRARY:
        if (k == 3) {
            home();
            break;
        }
        if (clip_count && k == 2) {
            library_row = selection;
            chosen = clips[selection];
            return_page = LIBRARY;
            if (held)
                open_clip_menu_popup();
            else
                play();
        }
        break;
    case CLIP_MENU:
        if (k == 3 || (k == 2 && selection == 4)) {
            library();
        } else if (k == 2) {
            if (selection == 0) {
                return_page = LIBRARY;
                play();
            } else if (selection == 1) {
                chosen.marks = count_clip_marks(&chosen);
                go(CLIP_INFO);
            } else if (selection == 2) {
                char cur[64];
                clip_display_name(&chosen, cur, sizeof cur);
                char *dot = strrchr(cur, '.');
                size_t slen = dot ? (size_t)(dot - cur) : strlen(cur);
                bool ascii = slen > 0 && slen < sizeof rename_buf;
                for (size_t i = 0; ascii && i < slen; ++i) {
                    unsigned char ch = (unsigned char)cur[i];
                    if (!((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') ||
                          (ch >= '0' && ch <= '9') || ch == '_' || ch == '-'))
                        ascii = false;
                }
                if (ascii)
                    snprintf(rename_buf, sizeof rename_buf, "%.*s", (int)slen, cur);
                else
                    rename_buf[0] = '\0';
                rename_err[0] = '\0';
                go(CLIP_RENAME);
            } else if (selection == 3) {
                return_page = LIBRARY;
                go(DELETE_CLIP);
            }
        }
        break;
    case CLIP_INFO:
        if (k >= 2) {
            library();
            open_clip_menu_popup();
        }
        break;
    case CLIP_RENAME:
        if (k == 3) {
            library();
        } else if (k == 2) {
            if (held || selection == 39) {
                char new_name[64];
                if (!rename_clip(&chosen, rename_buf, new_name, sizeof new_name)) {
                    snprintf(rename_err, sizeof rename_err, "重命名失败（重名或无效）");
                    lv_obj_invalidate(screen);
                } else {
                    snprintf(chosen.name, sizeof chosen.name, "%s", new_name);
                    chosen.id = 0;
                    library();
                    for (int i = 0; i < clip_count; ++i) {
                        if (strcmp(clips[i].name, new_name) == 0) {
                            library_row = i;
                            selection = i;
                            break;
                        }
                    }
                    lv_obj_invalidate(screen);
                }
            } else if (selection < 36) {
                size_t len = strlen(rename_buf);
                if (len + 1 < sizeof rename_buf) {
                    rename_buf[len] = rename_keys[selection];
                    rename_buf[len + 1] = '\0';
                    rename_err[0] = '\0';
                    lv_obj_invalidate(screen);
                }
            } else if (selection == 36) {
                size_t len = strlen(rename_buf);
                if (len > 0)
                    rename_buf[len - 1] = '\0';
                rename_err[0] = '\0';
                lv_obj_invalidate(screen);
            } else if (selection == 37) {
                rename_buf[0] = '\0';
                rename_err[0] = '\0';
                lv_obj_invalidate(screen);
            } else if (selection == 38) {
                library();
            }
        }
        break;
    case RESULT:
        if (k == 3 || (k == 2 && selection == 1))
            monitor();
        else if (k == 2 && !selection) {
            return_page = RESULT;
            play();
        } else if (k == 2)
            home();
        break;
    case DELETE_CLIP:
        if (k == 2 && selection == 1) {
            if (!delete_clip_file(&chosen))
                problem("删除失败");
            else
                library();
        } else if (k >= 2) {
            if (return_page == RESULT)
                go(RESULT);
            else
                library();
        }
        break;
    case PLAYBACK:
        if (k == 2)
            paused = !paused;
        if (k == 3) {
            stop_audio(false);
            if (return_page == RESULT)
                go(RESULT);
            else
                library();
        }
        break;
    case ERROR_PAGE:
        if (k >= 2)
            home();
        break;
    }
}

static void feedback(const hal_input_event_t *e)
{
    int k = e->key;
    const char *a = k == 0 ? "上一项" : k == 1 ? "下一项" : k == 2 ? "确认" : "返回", *hold = NULL;
    if (details_ui.visible)
        a = k == 0 ? "向上滚动" : k == 1 ? "向下滚动" : "返回";
    else if (confirm_ui.visible)
        a = k == 0 ? "左侧选项" : k == 1 ? "右侧选项" : k == 2 ? "确认" : "取消";
    else if (clip_menu_ui.visible) {
        a = k == 0 ? "上一项" : k == 1 ? "下一项" : k == 2 ? "确认" : "返回";
        if (clip_menu_ui.tag==MARKER_MENU_TAG && k==2) hold="编辑标记";
    }
    else if (overlay || volume_ui.visible)
        a = k == 0             ? "减小"
            : k == 1           ? "增大"
            : page == PLAYBACK ? "完成"
            : k == 2           ? "保存"
                               : "取消";
    else if (page == HOME) {
        if (k == 2 && !selection) {
            a = "录音预览";
            hold = "快速录音";
        }
        if (k == 3) {
            a = "退出";
            hold = "调整音量";
        }
    } else if (page == LIVE || page == MONITOR) {
        if (k == 2) {
            a = selection == RECORD_KEY  ? (page == LIVE ? "停止并保存" : "开始录音")
                : selection == PAUSE_KEY ? (paused ? "继续" : "暂停")
                                         : (page == LIVE ? "增益" : "设置");
            if (page == LIVE && selection == RECORD_KEY)
                hold = "时间标记";
            else if (!automatic())
                hold = "调整增益";
        } else if (k == 3) {
            if (page == LIVE)
                a = "停止并保存";
            hold = "调整音量";
        }
    } else if (page == PLAYBACK) {
        if (k < 2) {
            a = k ? "快进 5 秒" : "快退 5 秒";
            hold = k ? "连续快进" : "连续快退";
        }
        if (k == 2) {
            a = paused ? "继续" : "暂停";
            hold = "选择标记";
        }
        if (k == 3)
            hold = "调整音量";
    } else if (page == RESULT && k == 3)
        a = "返回录音";
    else if (page == SETTINGS || page == PROCESSING || page == MORE) {
        if (page == SETTINGS && items()[selection] == GAIN && automatic() && k == 2)
            a = "自动增益已开启";
        else if (k == 3)
            hold = "调整音量";
    } else if (page == LIBRARY) {
        if (clip_count && k == 2) {
            a = "试听";
            hold = "文件操作";
        }
        if (k == 3)
            hold = "调整音量";
    } else if (page == CLIP_MENU && k == 2)
        a = "确认";
    else if (page == CLIP_RENAME) {
        if (k == 2) {
            a = selection == 39 ? "保存" : selection == 38 ? "取消" : "输入";
            hold = "保存";
        } else if (k == 3)
            a = "取消";
    } else if (page == COUNTDOWN && k == 3)
        a = "取消";
    if (e->pressed && ((page == COUNTDOWN && k != 3) || (page == ERROR_PAGE && k < 2) ||
                       (page == LIBRARY && !clip_count && k != 3)))
        return;
    epass_key_indicator_event(&indicator, e, a, hold, EPASS_KEY_HOLD_MS);
}

static void keys(void)
{
    static bool down[4], fired[4];
    static uint32_t began[4], repeat[4];
    hal_input_event_t event;
    while (hal_input_next_event(&platform.input, &event)) {
        int k = event.key;
        if (k < 0 || k > 3)
            continue;
        last_key = lv_tick_get();
        if (asleep) {
            wake();
            ignore_release = true;
        }
        if (ignore_release) {
            if (!event.pressed)
                ignore_release = false;
            continue;
        }
        feedback(&event);
        if (epass_volume_overlay_handle_event(&volume_ui, &event)) {
            down[k] = false;
            continue;
        }
        if (details_ui.visible) {
            down[k] = false;
            if (epass_details_handle_event(&details_ui, &event) == EPASS_DIALOG_CANCEL)
                open_clip_menu_popup();
            continue;
        }
        if (confirm_ui.visible) {
            down[k] = false;
            epass_dialog_result_t r = epass_confirm_handle_event(&confirm_ui, &event);
            if (r == EPASS_DIALOG_CONFIRM || r == EPASS_DIALOG_CANCEL)
                handle_confirm_result(r);
            continue;
        }
        if (clip_menu_ui.visible) {
            down[k] = false;
            if (clip_menu_ui.tag==MARKER_MENU_TAG) {
                marker_menu_event(&event);
                continue;
            }
            epass_dialog_result_t r = epass_popup_menu_handle_event(&clip_menu_ui, &event);
            if (clip_menu_ui.tag==MARKER_EDIT_TAG) {
                if (r>=EPASS_DIALOG_ITEM_BASE) {
                    unsigned action=(unsigned)(r-EPASS_DIALOG_ITEM_BASE);
                    if ((playback_mark_count && action<3) || (!playback_mark_count && !action)) {
                        bool ok=save_playback_marker(action);
                        strcpy(mark_note,ok ? "标记已保存" : "标记未修改");
                        note_at=lv_tick_get();
                    }
                }
                if (r!=EPASS_DIALOG_NONE && r!=EPASS_DIALOG_MOVED && playback_mark_count)
                    marker_menu_refresh();
            } else if (r >= EPASS_DIALOG_ITEM_BASE)
                handle_clip_menu_result(r);
            continue;
        }
        if (overlay && page != PLAYBACK) {
            down[k] = false;
            edit_event(&event);
            continue;
        }
        if (event.pressed && !down[k]) {
            down[k] = true;
            fired[k] = false;
            began[k] = last_key;
        } else if (!event.pressed && down[k]) {
            down[k] = false;
            if (!fired[k])
                handle_key(k, false);
        }
    }
    if (overlay && epass_editor_tick(&editor, lv_tick_get()) == EPASS_EDIT_CHANGED)
        refresh_dialog();
    for (int k = 0; k < 4; k++) {
        if (!down[k] || lv_tick_elaps(began[k]) < EPASS_KEY_HOLD_MS)
            continue;
        if (!hold_allowed(k))
            continue;
        if (fired[k] && (k >= 2 || lv_tick_elaps(repeat[k]) < 140))
            continue;
        fired[k] = true;
        repeat[k] = lv_tick_get();
        handle_key(k, true);
    }
}

static lv_layer_t *layer;
static void box(int x, int y, int w, int h, int radius, int color)
{
    lv_draw_rect_dsc_t style;
    lv_draw_rect_dsc_init(&style);
    style.bg_color = lv_color_hex(color);
    style.bg_opa = LV_OPA_COVER;
    style.radius = width(radius);
    lv_area_t area = {width(x), height(y), width(x + w) - 1, height(y + h) - 1};
    lv_draw_rect(layer, &style, &area);
}

static void label(const char *str, int x, int y, int w, int font, int color, lv_text_align_t align)
{
    lv_draw_label_dsc_t style;
    lv_draw_label_dsc_init(&style);
    style.font = fonts[font];
    style.color = lv_color_hex(color);
    style.align = align;
    style.text = str;
    style.text_local = 1;
    int top = height(y) - style.font->line_height / 2;
    lv_area_t area = {width(x), top, width(x + w) - 1, top + style.font->line_height - 1};
    lv_draw_label(layer, &style, &area);
}

static void center(const char *s, int y, int font, int color)
{
    label(s, 0, y, 360, font, color, LV_TEXT_ALIGN_CENTER);
}

static void duration(char *s, unsigned sec)
{
    if (sec >= 3600)
        snprintf(s, 32, "%u:%02u:%02u", sec / 3600, sec / 60 % 60, sec % 60);
    else
        snprintf(s, 32, "%02u:%02u", sec / 60, sec % 60);
}

static void timeline(unsigned ms)
{
    const Meter *trace = page == RESULT ? &saved_view : &view;
    int cursor = page == MONITOR || ms >= 1920 ? 288 : (int)ms * 150 / 1000;
    int step = ms / 100;
    for (int j = -20; j <= 24; j++) {
        int tick = step + j;
        int x = cursor + (tick * 100 - (int)ms) * 150 / 1000;
        if (x < 0 || x >= 360 || tick < 0)
            continue;
        box(x, 232, 1, tick % 5 ? 6 : 14, 0, tick % 5 ? 0x505957 : GRAY);
        if (page != MONITOR && tick % 5 == 0 && x >= 36 && x <= 324) {
            char s[32];
            snprintf(s, sizeof s, "%02d:%02d%s", tick / 600, tick / 10 % 60, tick % 10 ? ".5" : "");
            label(s, x - 36, 202, 72, 0, GRAY, LV_TEXT_ALIGN_CENTER);
        }
    }
    unsigned live_marks[98];
    const unsigned *points=page==PLAYBACK ? playback_marks : live_marks;
    unsigned count=page==PLAYBACK ? playback_mark_count :
                   page==LIVE ? recording_marks_ms(live_marks,98) : 0;
    for (unsigned i=0;i<count;i++) {
        int64_t x=cursor+((int64_t)points[i]-ms)*150/1000;
        if (x<0 || x>=360) continue;
        bool focus=page==PLAYBACK && clip_menu_ui.visible &&
                   clip_menu_ui.tag==MARKER_MENU_TAG && i==marker_focus;
        int color=focus ? LIGHT : 0xa6abae;
        box((int)x,246,2,175,0,color);
        char marker[12];
        snprintf(marker,sizeof marker,"%u",i+1);
        label(marker,(int)x-16,174,32,0,color,LV_TEXT_ALIGN_CENTER);
    }
    box(0, 334, 360, 1, 0, 0x404945);
    for (unsigned i = 0; i < trace->bars && i < 100; i++) {
        int x = cursor - 3 * (int)(i + 1);
        if (x < 0)
            break;
        int v = trace->wave[(trace->bars - 1 - i) % 128];
        int h = v == 255 ? 84 : 1 + v * 82 / 100;
        box(x, 334 - h, 2, 2 * h, 1,
            v == 255         ? 0xffbc58
            : page == RESULT ? RED
            : page == LIVE   ? (paused ? 0xb6787b : RED)
                             : BLUE);
    }
    box(cursor, 249, 2, 173, 0, WHITE);
    box(cursor - 2, 247, 6, 6, 3, WHITE);
}

static void tile(int index, int x, int y, int w, int h)
{
    if (selection == index) {
        box(x, y, w, h, 14, LIGHT);
        box(x + 3, y + 3, w - 6, h - 6, 11, 0x24354a);
    } else
        box(x, y, w, h, 14, 0x303030);
}

static void sliders(int x, int y, int color)
{
    for (int i = -1; i <= 1; ++i) {
        int cy = y + i * 13;
        box(x - 19, cy - 2, 38, 4, 2, color);
        box(x + (i ? -12 : 3), cy - 5, 10, 10, 5, color);
    }
}

static void draw_home(void)
{
    static const char *titles[] = {"开始录音", "设置", "录音列表"};
    box(0, 0, 360, 640, 0, 0x242424);
    label("录音机", 20, 48, 320, 2, WHITE, LV_TEXT_ALIGN_LEFT);
    for (int i = 0; i < 3; i++) {
        int x = 20 + i % 2 * 167, y = 92 + i / 2 * 160;
        tile(i, x, y, 153, 146);
        int cx = x + 76, cy = y + 54;
        if (!i) {
            box(cx - 23, cy - 23, 46, 46, 23, WHITE);
            box(cx - 20, cy - 20, 40, 40, 20, selection == i ? 0x24354a : 0x303030);
            box(cx - 15, cy - 15, 30, 30, 15, RED);
        } else if (i == 1)
            sliders(cx, cy, LIGHT);
        else
            for (int j = -1; j <= 1; j++) {
                box(cx - 21, cy + 14 * j - 3, 6, 6, 3, LIGHT);
                box(cx - 9, cy + 14 * j - 2, 30, 4, 2, LIGHT);
            }
        label(titles[i], x, y + 109, 153, 1, WHITE, LV_TEXT_ALIGN_CENTER);
    }
}

static void controls(bool ready)
{
    const char *titles[] = {paused ? "继续" : "暂停", ready ? "录制" : "停止并保存",
                            ready ? "设置" : "增益"};
    for (int i = 0; i < 3; i++) {
        if (page == PLAYBACK && i != RECORD_KEY)
            continue;
        if (i == SETTINGS_KEY && !ready && automatic())
            continue;
        int cx = 70 + 110 * i, cy = 520;
        bool focus = selection == i;
        int fg = ready && i == PAUSE_KEY ? 0x63686b : focus ? LIGHT : WHITE;
        if (focus) {
            box(cx - 43, cy - 43, 86, 86, 43, LIGHT);
            box(cx - 40, cy - 40, 80, 80, 40, BG);
        }
        box(cx - 36, cy - 36, 72, 72, 36, i == RECORD_KEY ? WHITE : 0x303437);
        if (i == RECORD_KEY) {
            if (page == PLAYBACK) {
                if (paused) {
                    for (int j = 0; j < 15; j++)
                        box(cx - 11 + 2 * j, cy - 16 + j, 2, 32 - 2 * j, 0, 0x205a99);
                } else {
                    box(cx - 11, cy - 14, 7, 28, 2, 0x205a99);
                    box(cx + 4, cy - 14, 7, 28, 2, 0x205a99);
                }
            } else if (ready)
                box(cx - 19, cy - 19, 38, 38, 19, RED);
            else
                box(cx - 14, cy - 14, 28, 28, 5, RED);
        } else if (i == SETTINGS_KEY)
            sliders(cx, cy, fg);
        else if (paused) {
            for (int k = 0; k < 12; k++)
                box(cx - 10 + 2 * k, cy - 14 + k, 2, 28 - 2 * k, 0, fg);
        } else {
            box(cx - 11, cy - 14, 7, 28, 2, fg);
            box(cx + 4, cy - 14, 7, 28, 2, fg);
        }
        label(page == PLAYBACK ? titles[PAUSE_KEY] : titles[i], cx - 55, 591, 110, 1, fg,
              LV_TEXT_ALIGN_CENTER);
    }
}

static void draw_recorder(void)
{
    char s[128], clock[32];
    bool playing = page == PLAYBACK, ready = page == MONITOR;
    unsigned ms = (uint64_t)view.samples * 1000 / view.rate;
    box(0, 0, 360, 48, 0, 0x101010);
    label(playing ? "录音试听" : "录音机", 14, 24, 150, 2, WHITE, LV_TEXT_ALIGN_LEFT);
    if (ready)
        snprintf(s, sizeof s, "%s  ·  %s", choices[MODE][settings.value[MODE]],
                 choices[RATE][settings.value[RATE]]);
    else if (view.id)
        snprintf(s, sizeof s, "REC_%04u.wav", view.id);
    else
        strcpy(s, "正在创建");
    label(s, 146, 24, 200, 0, GRAY, LV_TEXT_ALIGN_RIGHT);
    const char *state = view.error ? view.error
                        : ready    ? view.samples ? "准备就绪" : "正在连接麦克风"
                        : paused   ? "已暂停"
                        : playing  ? "试听中"
                                   : "录音中";
    bool warn = !playing && !paused && !view.error && (view.clipped || view.silent >= 100);
    if (warn)
        state = view.clipped ? "电平过高" : "未检测到声音";
    else if (ready && !view.error && view.samples && settings.value[PREROLL] &&
             !settings.value[DELAY]) {
        snprintf(s, sizeof s, "准备就绪  ·  预录 %s", choices[PREROLL][settings.value[PREROLL]]);
        state = s;
    }
    if (!view.error && !ready && mark_note[0] && lv_tick_elaps(note_at) < 1400)
        state = mark_note;
    center(state, 88, 1,
           view.error         ? RED
           : warn             ? 0xf1ba5f
           : ready || playing ? LIGHT
           : paused           ? 0xf1ba5f
                              : RED);
    duration(clock, ready ? 0 : ms / 1000);
    snprintf(s, sizeof s, "%s.%02u", clock, ready ? 0 : ms / 10 % 100);
    center(s, 145, 3, WHITE);
    timeline(ms);
    if (!playing) {
        {
            unsigned elapsed = ready ? 0 : ms / 1000;
            unsigned left = free_seconds > elapsed ? free_seconds - elapsed : 0;
            unsigned timer = minutes[settings.value[TIMER]] * 60;
            bool timed = timer && timer <= free_seconds;
            if (timed)
                left = timer > elapsed ? timer - elapsed : 0;
            if (!free_seconds)
                snprintf(s, sizeof s, "%s", storage_last_error());
            else if (left >= 3600)
                snprintf(s, sizeof s, "%s %u 小时 %02u 分", timed ? "定时剩余" : "可录约",
                         left / 3600, left / 60 % 60);
            else
                snprintf(s, sizeof s, "%s %02u:%02u", timed ? "定时剩余" : "可录约", left / 60,
                         left % 60);
            label(s, 18, 449, 225, 0, left < 60 ? RED : GRAY, LV_TEXT_ALIGN_LEFT);
            if (automatic())
                strcpy(s, "自动增益");
            else
                snprintf(s, sizeof s, "增益 %+d dB", gain_db);
            label(s, 238, 449, 104, 0, GRAY, LV_TEXT_ALIGN_RIGHT);
        }
        controls(ready);
        return;
    }
    duration(clock, chosen.samples / chosen.rate);
    snprintf(s, sizeof s, "%s  ·  %u Hz  ·  音量 %d%%", clock, view.rate, volume);
    center(s, 460, 0, GRAY);
    controls(false);
}

static void draw_list(void)
{
    const char *title = page == LIBRARY      ? "录音列表"
                        : page == SETTINGS   ? "录音设置"
                        : page == PROCESSING ? "音频处理"
                                             : "更多设置";
    box(0, 0, 360, 48, 0, 0x101010);
    label(title, 14, 24, 192, 2, WHITE, LV_TEXT_ALIGN_LEFT);
    if (!rows()) {
        center("暂无录音", 310, 1, GRAY);
        return;
    }
    char info[96];
    snprintf(info, sizeof info, "%d / %d", selection + 1, rows());
    label(info, 196, 24, 150, 0, GRAY, LV_TEXT_ALIGN_RIGHT);
    box(0, 48, 360, 68, 0, 0x141414);
    if (page == LIBRARY) {
        Clip c = clips[selection];
        clip_display_name(&c, info, sizeof info);
        label(info, 18, 68, 324, 1, WHITE, LV_TEXT_ALIGN_LEFT);
        if (c.marks > 0)
            snprintf(info, sizeof info, "%u Hz · 16 bit · %.1f MB · %u 标记",
                     c.rate, (c.samples * 2.0 + 44.0) / 1048576.0, c.marks);
        else
            snprintf(info, sizeof info, "%u Hz  ·  16 bit  ·  %.1f MB",
                     c.rate, (c.samples * 2.0 + 44.0) / 1048576.0);
    } else {
        int id = items()[selection];
        label(names[id], 18, 68, 324, 1, WHITE, LV_TEXT_ALIGN_LEFT);
        snprintf(info, sizeof info, "%s",
                 id == GAIN && automatic() ? "请先在音频处理中关闭自动增益" : descriptions[id]);
    }
    label(info, 18, 96, 324, 0, GRAY, LV_TEXT_ALIGN_LEFT);
    int first = selection >= 11 ? selection - 10 : 0;
    for (int i = first; i < rows() && i < first + 11; i++) {
        int y = 140 + (i - first) * 42;
        if (i == selection)
            box(8, y - 20, 340, 41, 8, LIGHT);
        box(10, y - 18, 336, 37, 6, i == selection ? 0x292929 : 0x202020);
        int fg = WHITE;
        char left[96], right[96] = "";
        if (page == LIBRARY) {
            clip_display_name(&clips[i], left, sizeof left);
            duration(right, clips[i].samples / clips[i].rate);
        } else {
            int id = items()[i];
            strcpy(left, names[id]);
            if (id == GAIN && automatic()) {
                strcpy(right, "自动");
                fg = GRAY;
            } else if (id == GAIN)
                snprintf(right, sizeof right, "%+d dB", settings.value[id] - 12);
            else if (id < OPTION_COUNT)
                snprintf(right, sizeof right, "%s", choices[id][settings.value[id]]);
            else
                strcpy(right, ">");
        }
        label(left, 25, y, 186, 1, fg, LV_TEXT_ALIGN_LEFT);
        label(right, 198, y, 135, 0, LIGHT, LV_TEXT_ALIGN_RIGHT);
    }
    if (rows() > 11)
        box(353, 122 + 380 * selection / (rows() - 1), 3, 76, 1, 0x525252);
}

static void draw(lv_event_t *event)
{
    layer = lv_event_get_layer(event);
    char s[128];
    if (page == HOME) {
        draw_home();
        if (recovered_count) {
            snprintf(s, sizeof s, "已恢复 %u 段录音", recovered_count);
            center(s, 607, 0, LIGHT);
        }
    } else if (page == MONITOR || page == LIVE || page == PLAYBACK)
        draw_recorder();
    else if (page == COUNTDOWN) {
        int32_t left = (int32_t)(deadline - lv_tick_get());
        snprintf(s, sizeof s, "%d", left > 0 ? (left + 999) / 1000 : 0);
        center("即将开始录音", 210, 2, WHITE);
        center(s, 310, 3, LIGHT);

    } else if (page == ERROR_PAGE) {
        center(error_text, 300, 1, RED);

    } else if (page == RESULT) {
        static const char *options[] = {"立即试听", "返回录音界面", "回到主页"};
        char time[32];
        duration(time, saved_view.samples / saved_view.rate);
        center("已保存", 90, 1, LIGHT);
        center(time, 146, 3, WHITE);
        snprintf(s, sizeof s, "REC_%04u.wav", chosen.id);
        center(s, 32, 1, GRAY);
        timeline((uint64_t)saved_view.samples * 1000 / saved_view.rate);
        box(32, 389, 296, 234, 14, 0x454a54);
        box(33, 390, 294, 232, 13, 0x26282c);
        center("录音完成", 423, 2, WHITE);
        for (int i = 0; i < 3; i++) {
            int y = 473 + i * 52;
            box(48, y - 21, 264, 42, 8, selection == i ? 0x3584e4 : 0x303437);
            center(options[i], y, 1, WHITE);
        }
    } else if (page == CLIP_MENU) {
        static const char *const opts[] = {"试听录音", "文件详情", "重命名", "删除录音", "返回"};
        clip_display_name(&chosen, s, sizeof s);
        box(0, 0, 360, 48, 0, 0x101010);
        label("录音操作", 16, 24, 200, 2, WHITE, LV_TEXT_ALIGN_LEFT);
        center(s, 118, 1, LIGHT);
        char clock[32], info[96];
        duration(clock, chosen.rate ? chosen.samples / chosen.rate : 0);
        snprintf(info, sizeof info, "%s  ·  %u KB  ·  %u 标记",
                 clock, (chosen.samples * 2 + 44) / 1024, chosen.marks);
        center(info, 152, 0, GRAY);
        for (int i = 0; i < 5; ++i) {
            int y = 240 + i * 58;
            if (i == selection)
                box(28, y - 24, 304, 48, 10, LIGHT);
            box(30, y - 22, 300, 44, 8, i == selection ? 0x292929 : 0x202020);
            center(opts[i], y, 1, i == 3 ? RED : WHITE);
        }
    } else if (page == CLIP_INFO) {
        char name[64], clock[32], line[128];
        clip_display_name(&chosen, name, sizeof name);
        duration(clock, chosen.rate ? chosen.samples / chosen.rate : 0);
        box(0, 0, 360, 56, 0, 0x101010);
        label("录音详情", 18, 28, 320, 2, WHITE, LV_TEXT_ALIGN_LEFT);
        snprintf(line, sizeof line, "文件名: %s", name);
        label(line, 20, 110, 320, 1, WHITE, LV_TEXT_ALIGN_LEFT);
        snprintf(line, sizeof line, "时长: %s", clock);
        label(line, 20, 158, 320, 0, LIGHT, LV_TEXT_ALIGN_LEFT);
        snprintf(line, sizeof line, "采样率: %u Hz", chosen.rate);
        label(line, 20, 198, 320, 0, GRAY, LV_TEXT_ALIGN_LEFT);
        label("格式: 16 bit 单声道 PCM (WAV)", 20, 238, 320, 0, GRAY, LV_TEXT_ALIGN_LEFT);
        snprintf(line, sizeof line, "大小: %u 字节 (%.2f MB)",
                 chosen.samples * 2u + 44u, (chosen.samples * 2.0 + 44.0) / 1048576.0);
        label(line, 20, 278, 320, 0, GRAY, LV_TEXT_ALIGN_LEFT);
        snprintf(line, sizeof line, "时间标记: %u 个", chosen.marks);
        label(line, 20, 318, 320, 0, GRAY, LV_TEXT_ALIGN_LEFT);
        center("按 3 / 4 返回", 560, 0, GRAY);
    } else if (page == CLIP_RENAME) {
        box(0, 0, 360, 56, 0, 0x101010);
        label("重命名录音", 18, 28, 320, 2, WHITE, LV_TEXT_ALIGN_LEFT);
        char orig[64];
        clip_display_name(&chosen, orig, sizeof orig);
        label(orig, 18, 120, 324, 0, GRAY, LV_TEXT_ALIGN_LEFT);
        if (rename_err[0])
            center(rename_err, 368, 0, RED);
        box(0, 415, 360, 225, 0, 0x242831);
        box(11, 424, 337, 36, 8, 0x161a22);
        char disp[64];
        snprintf(disp, sizeof disp, "%s%s", rename_buf[0] ? rename_buf : "输入新文件名", rename_buf[0] ? "|" : "");
        label(disp, 24, 442, 312, 1, rename_buf[0] ? WHITE : GRAY, LV_TEXT_ALIGN_LEFT);
        for (int i = 0; i < 40; ++i) {
            int col = i % 10, row = i / 10;
            int x = 11 + col * 34, y = 469 + row * 43;
            bool foc = (selection == i);
            box(x, y, 31, 37, 5, foc ? LIGHT : (i == 38 ? 0x465164 : 0x343944));
            char key[8];
            if (i < 36)
                snprintf(key, sizeof key, "%c", rename_keys[i]);
            else
                snprintf(key, sizeof key, "%s", i == 36 ? "退" : i == 37 ? "清" : i == 38 ? "关" : "存");
            label(key, x, y + 18, 31, 0, foc ? 0x14263b : WHITE, LV_TEXT_ALIGN_CENTER);
        }
    } else if (page == DELETE_CLIP || page == DISCARD) {
        if (page != DISCARD) {
            clip_display_name(&chosen, s, sizeof s);
            center(s, 146, 2, WHITE);
            char clock[32];
            duration(clock, chosen.rate ? chosen.samples / chosen.rate : 0);
            snprintf(s, sizeof s, "%s  ·  %u Hz  ·  %u KB", clock, chosen.rate,
                     (chosen.samples * 2 + 44) / 1024);
            center(s, 192, 0, GRAY);
        }
        center(page == DISCARD ? "放弃当前录音段？" : "删除这段录音？", 256, 2, WHITE);
        for (int i = 0; i < rows(); i++) {
            int y = 342 + i * 60;
            if (i == selection)
                box(22, y - 26, 316, 52, 10, LIGHT);
            box(24, y - 24, 312, 48, 8, i == selection ? 0x292929 : 0x202020);
            center(i == 0 ? "取消" : page == DISCARD ? "确认放弃" : "确认删除", y, 1, WHITE);
        }
    } else
        draw_list();
}

static void update(void)
{
    if (page == COUNTDOWN) {
        if ((int32_t)(lv_tick_get() - deadline) >= 0)
            start_record();
        else {
            lv_obj_invalidate(screen);
            return;
        }
    }
    if (page != MONITOR && page != LIVE && page != PLAYBACK && page != DISCARD)
        return;
    Meter latest = snapshot();
    if (!latest.done && (page == LIVE || page == DISCARD) && lv_tick_elaps(protect_at) >= 2000) {
        protect_at = lv_tick_get();
        low_count = battery_critical() ? low_count + 1 : 0;
        if (low_count >= 3 || remaining(rates[settings.value[RATE]]) <= 3) {
            if (overlay) edit_close(false);
            finish(false);
            if (page == RESULT)
                problem(low_count >= 3 ? "低电量，录音已保存" : "空间不足，录音已保存");
            return;
        }
    }
    if (latest.done && page != MONITOR) {
        if (page == PLAYBACK) {
            if (latest.error) {
                stop_audio(false);
                problem(latest.error);
            } else {
                stop_audio(false);
                if (return_page == RESULT)
                    go(RESULT);
                else
                    library();
            }
        } else
            finish(false);
        return;
    }
    if (!!latest.clipped != !!view.clipped || (latest.silent >= 100) != (view.silent >= 100) ||
        latest.error != view.error || latest.id != view.id ||
        (latest.samples != 0 && !view.samples))
        lv_obj_invalidate(screen);
    else if (latest.bars != view.bars && page != DISCARD) {
        lv_area_t area = {0, height(page == MONITOR ? 198 : 106), platform.width - 1, height(470)};
        lv_obj_invalidate_area(screen, &area);
    }
    view = latest;
}

int main(int argc,char **argv)
{
    ssize_t self_len=readlink("/proc/self/exe",self_executable,sizeof self_executable-1);
    if (self_len>0 && (size_t)self_len<sizeof self_executable) {
        self_executable[self_len]=0;
        route_playback=access(EPASS_SONIX_PATH,X_OK)==0;
    }
    bool return_library=argc>=2 && !strcmp(argv[1],"--library");
    if (return_library && argc>=3) {
        long value=strtol(argv[2],NULL,10);
        volume=(int)(value<0 ? 0 : value>100 ? 100 : value);
    }
    signal(SIGTERM, stop_signal);
    signal(SIGINT, stop_signal);
    if (!iv_platform_init(&platform))
        return 1;
    const int sizes[] = {14, 18, 23, 49};
    for (int i = 0; i < 4; i++) {
        fonts[i] = lv_freetype_font_create(FONT_BODY_PATH, LV_FREETYPE_FONT_RENDER_MODE_BITMAP,
                                           height(sizes[i]), LV_FREETYPE_FONT_STYLE_NORMAL);
        if (!fonts[i])
            fonts[i] = LV_FONT_DEFAULT;
    }
    screen = lv_screen_active();
    lv_obj_set_style_bg_color(screen, lv_color_hex(BG), 0);
    lv_obj_remove_flag(screen, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(screen, draw, LV_EVENT_DRAW_MAIN, NULL);
    shared_ui_init();
    epass_key_indicator_init(&indicator, fonts[1], fonts[0]);
    recovered_count = recover();
    load_settings(&settings);
    if (return_library) library(); else home();
    view=snapshot();
    while (!exiting) {
        keys();
        update();
        epass_volume_overlay_tick(&volume_ui);
        if (clip_menu_ui.visible && clip_menu_ui.tag==MARKER_MENU_TAG) {
            uint32_t held;
            if (epass_adjust_poll_ex(&marker_hold,lv_tick_get(),150,&held))
                marker_menu_move(marker_hold.dir);
        } else epass_popup_menu_tick(&clip_menu_ui);
        epass_details_tick(&details_ui);
        epass_key_indicator_tick(&indicator);
        power_tick();
        uint32_t delay = lv_timer_handler();
        usleep((delay > 10 ? 10 : delay + 1) * 1000);
    }
    wake();
    shutdown_audio();
    save_settings(&settings);
    epass_key_indicator_deinit(&indicator);
    epass_details_deinit(&details_ui);
    epass_popup_menu_deinit(&clip_menu_ui);
    epass_confirm_deinit(&confirm_ui);
    epass_volume_overlay_deinit(&volume_ui);
    if (dialog)
        lv_obj_delete(dialog);
    iv_platform_destroy(&platform);
    if (handoff_recording[0]) {
        char value[8];
        snprintf(value,sizeof value,"%d",(int)volume);
        execl(EPASS_SONIX_PATH,EPASS_SONIX_PATH,"--recordings",handoff_recording,value,
              self_executable,(char *)NULL);
        execl(self_executable,self_executable,"--library",value,(char *)NULL);
    }
    return 0;
}
