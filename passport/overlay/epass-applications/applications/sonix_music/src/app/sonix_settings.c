#define _POSIX_C_SOURCE 200809L
#include "sonix_app.h"
#include "epass_widgets.h"

#include <stdio.h>

static const char *resume_mode_name(sonix_resume_mode_t m)
{
    static const char *const names[SONIX_RESUME_COUNT] = {
        "关闭", "恢复队列暂停", "开机自动续播"
    };
    return (unsigned)m < SONIX_RESUME_COUNT ? names[m] : names[0];
}

static void setting_edit_format(int id, int val, char *val_out, size_t val_sz,
                                const char **title_out, const char **desc_out)
{
    static const unsigned vol_caps[] = { 0, 20, 30, 40, 50, 60, 80 };
    static const unsigned fps_caps[] = { 15, 22, 30 };
    static const char *const timer_names[] = {
        "关闭", "播完本曲", "15 分钟", "30 分钟", "60 分钟", "90 分钟"
    };
    switch (id) {
    case 0:
        *title_out = "开机续播";
        *desc_out = "重启恢复队列与断点";
        snprintf(val_out, val_sz, "%s", resume_mode_name((sonix_resume_mode_t)val));
        break;
    case 1:
        *title_out = "播放方式";
        *desc_out = "切换列表循环方式";
        snprintf(val_out, val_sz, "%s", mode_name((play_mode_t)val));
        break;
    case 2:
        *title_out = "音频输出";
        *desc_out = "切换 24/16 位输出";
        snprintf(val_out, val_sz, "%s", val ? "强制16位" : "24位优先");
        break;
    case 3:
        *title_out = "回放增益";
        *desc_out = "按标签平衡曲目响度";
        snprintf(val_out, val_sz, "%s", val ? "开启(音轨)" : "关闭");
        break;
    case 4: {
        *title_out = "开机音量上限";
        *desc_out = "开机限制最大音量";
        unsigned cap = vol_caps[(unsigned)val % 7u];
        if (cap == 0) snprintf(val_out, val_sz, "不限制");
        else snprintf(val_out, val_sz, "%u%%", cap);
        break;
    }
    case 5: {
        *title_out = "画面帧率上限";
        *desc_out = "限制频谱动画帧率";
        unsigned fps = fps_caps[(unsigned)val % 3u];
        snprintf(val_out, val_sz, "%u FPS", fps);
        break;
    }
    case 6:
        *title_out = "频谱音画延迟";
        *desc_out = "补偿缓冲音画延迟";
        if (val < 0) snprintf(val_out, val_sz, "自动");
        else snprintf(val_out, val_sz, "%d ms", val * 20);
        break;
    case 7:
    default:
        *title_out = "定时停止";
        *desc_out = "定时结束后停播";
        snprintf(val_out, val_sz, "%s", timer_names[(unsigned)val % SONIX_SLEEP_CHOICES]);
        break;
    }
}

static int setting_current_val(const sonix_app_t *app, int id)
{
    static const unsigned vol_caps[] = { 0, 20, 30, 40, 50, 60, 80 };
    switch (id) {
    case 0: return (int)app->state_cfg.resume_mode;
    case 1: return (int)atomic_load(&app->audio.play_mode);
    case 2: return atomic_load(&app->audio.force_16bit) ? 1 : 0;
    case 3: return app->state_cfg.rg_enabled ? 1 : 0;
    case 4:
        for (int i = 0; i < 7; ++i)
            if (vol_caps[i] == app->state_cfg.startup_vol_cap)
                return i;
        return 0;
    case 5:
        return app->state_cfg.vis_fps_cap == 15u ? 0 :
               (app->state_cfg.vis_fps_cap == 22u ? 1 : 2);
    case 6: {
        int cur = app->state_cfg.vis_delay_ms < 0 ? -1 : (app->state_cfg.vis_delay_ms / 20);
        return cur > 14 ? 14 : cur;
    }
    case 7:
        return (int)(app->sleep_timer.choice % SONIX_SLEEP_CHOICES);
    default:
        return 0;
    }
}

void setting_item_display(const sonix_app_t *app, size_t idx,
                          char *title_out, size_t title_sz,
                          char *val_out, size_t val_sz,
                          char *desc_out, size_t desc_sz)
{
    if (idx < 8u) {
        const char *title = "", *desc = "";
        setting_edit_format((int)idx, setting_current_val(app, (int)idx),
                            val_out, val_sz, &title, &desc);
        snprintf(title_out, title_sz, "%s", title);
        snprintf(desc_out, desc_sz, "%s", desc);
        if (idx == 7u) {
            unsigned rem = sonix_sleep_timer_remaining(&app->sleep_timer, now_ms());
            if (rem)
                snprintf(val_out, val_sz, "余 %u 分钟", rem);
        }
        return;
    }
    if (idx == 8u) {
        bool busy = atomic_load(&app->library.scanning) || atomic_load(&app->library.indexing);
        snprintf(title_out, title_sz, "重新扫描曲库");
        snprintf(val_out, val_sz, "%s", busy ? "进行中 >" : ">");
        if (busy) {
            unsigned done = 0, total = 0;
            music_library_copy_progress((music_library_t *)&app->library, NULL,
                                        &done, &total, desc_out, desc_sz);
        } else {
            snprintf(desc_out, desc_sz, "重读标签与搜索缓存");
        }
        return;
    }
    if (idx == 9u) {
        snprintf(title_out, title_sz, "解码性能测试");
        snprintf(val_out, val_sz, "%s", app->bench_active ? "取消 >" : ">");
        snprintf(desc_out, desc_sz, "%s",
                 app->bench_status_text[0] ? app->bench_status_text
                                           : "测试测试集解码吞吐");
        return;
    }
    if (idx == 11u) {
        snprintf(title_out, title_sz, "操作指引");
        snprintf(val_out, val_sz, ">");
        snprintf(desc_out, desc_sz, "查看各界面的按键和操作示例");
        return;
    }
    snprintf(title_out, title_sz, "系统信息");
    snprintf(val_out, val_sz, ">");
    snprintf(desc_out, desc_sz, "硬件与运行状态详情");
}

void setting_edit_refresh(sonix_app_t *app)
{
    if (!app->setting_edit_overlay)
        return;
    const char *title = "", *desc = "";
    char val[64] = {0};
    setting_edit_format(app->setting_edit_id, app->editor.value, val, sizeof(val), &title, &desc);
    lv_label_set_text(app->setting_edit_title, title);
    lv_label_set_text_fmt(app->setting_edit_value, "<  %s  >", val);
    lv_label_set_text(app->setting_edit_desc, desc);
}

static void setting_edit_open_item(sonix_app_t *app, int id)
{
    if (id < 0 || id >= 8)
        return;
    app->setting_edit_id = id;
    int lo, hi;
    if (!setting_bounds(id, &lo, &hi))
        return;
    epass_editor_begin(&app->editor, lo, hi, setting_current_val(app, id),
                       id == 6 ? EPASS_EDIT_ACCELERATE :
                       setting_is_multi(id) ? EPASS_EDIT_REPEAT : EPASS_EDIT_CHOICE);
    app->setting_edit_open = true;
    cursor_cancel(app);
    setting_edit_refresh(app);
    lv_obj_remove_flag(app->setting_edit_overlay, LV_OBJ_FLAG_HIDDEN);
    lv_obj_update_layout(app->setting_edit_overlay);
    lv_obj_center(app->setting_edit_overlay);
    lv_obj_move_foreground(app->setting_edit_overlay);
}

bool setting_is_multi(int id)
{
    return id == 4 || id == 6 || id == 7;
}

bool setting_bounds(int id, int *lo, int *hi)
{
    switch (id) {
    case 0: *lo = 0; *hi = SONIX_RESUME_COUNT - 1; return true;
    case 1: *lo = 0; *hi = PLAY_MODE_COUNT - 1; return true;
    case 2:
    case 3: *lo = 0; *hi = 1; return true;
    case 4: *lo = 0; *hi = 6; return true;
    case 5: *lo = 0; *hi = 2; return true;
    case 6: *lo = -1; *hi = 14; return true;
    case 7: *lo = 0; *hi = SONIX_SLEEP_CHOICES - 1; return true;
    default: return false;
    }
}

void setting_edit_step(sonix_app_t *app, int delta, bool clamp_bounds)
{
    if (epass_editor_step(&app->editor, delta, clamp_bounds) == EPASS_EDIT_CHANGED)
        setting_edit_refresh(app);
}

void setting_edit_close(sonix_app_t *app, bool save)
{
    static const unsigned vol_caps[] = { 0, 20, 30, 40, 50, 60, 80 };
    static const unsigned fps_caps[] = { 15, 22, 30 };
    if (!app->setting_edit_open)
        return;
    app->setting_edit_open = false;
    epass_adjust_cancel(&app->editor.hold);
    lv_obj_add_flag(app->setting_edit_overlay, LV_OBJ_FLAG_HIDDEN);
    if (!save)
        return;

    int val = app->editor.value;
    bool commit_cfg = true;
    switch (app->setting_edit_id) {
    case 0:
        app->state_cfg.resume_mode = (sonix_resume_mode_t)val;
        break;
    case 1:
        app->state_cfg.play_mode = (play_mode_t)val;
        music_audio_set_mode(&app->audio, (play_mode_t)val);
        break;
    case 2: {
        bool force = val != 0;
        bool prev = atomic_load(&app->audio.force_16bit);
        atomic_store(&app->audio.force_16bit, force);
        app->state_cfg.force_16bit = force;
        if (force != prev && app->audio.active)
            music_audio_reopen(&app->audio);
        break;
    }
    case 3:
        app->state_cfg.rg_enabled = val != 0;
        atomic_store(&app->audio.rg_enabled, app->state_cfg.rg_enabled);
        break;
    case 4:
        app->state_cfg.startup_vol_cap = vol_caps[(unsigned)val % 7u];
        break;
    case 5:
        app->state_cfg.vis_fps_cap = fps_caps[(unsigned)val % 3u];
        break;
    case 6:
        app->state_cfg.vis_delay_ms = val < 0 ? -1 : (val * 20);
        atomic_store(&app->audio.vis_delay_ms, app->state_cfg.vis_delay_ms);
        break;
    case 7:
        commit_cfg = false;
        sonix_sleep_timer_clear(&app->sleep_timer);
        for (int i = 0; i < val; ++i)
            sonix_sleep_timer_cycle(&app->sleep_timer, now_ms());
        atomic_store(&app->audio.stop_after_current,
                     sonix_sleep_timer_is_track_end(&app->sleep_timer));
        break;
    default:
        commit_cfg = false;
        break;
    }
    if (commit_cfg)
        state_commit(app, SONIX_PERSIST_CFG);
    update_settings(app);
}

void update_settings(sonix_app_t *app)
{
    if (app->page != PAGE_LIST || app->list_mode != LIST_SETTINGS)
        return;
    for (unsigned row = 0; row < LIST_ROWS; ++row) {
        size_t idx = app->list_offset + row;
        if (idx >= SETTINGS_ITEMS)
            continue;
        char title[128], val[40], desc[128];
        setting_item_display(app, idx, title, sizeof(title), val, sizeof(val), desc, sizeof(desc));
        snprintf(app->list_sub_cache[row], sizeof(app->list_sub_cache[row]), "%s", title);
        snprintf(app->list_meta_cache[row], sizeof(app->list_meta_cache[row]), "%s", desc);
        snprintf(app->list_val_cache[row], sizeof(app->list_val_cache[row]), "%s", val);
        if (app->list_values[row])
            lv_label_set_text(app->list_values[row], val);
    }
    set_list_focus(app, app->list_focus_row);
}

void setting_activate_item(sonix_app_t *app, size_t idx)
{
    if (idx < 8u) {
        setting_edit_open_item(app, (int)idx);
        return;
    }
    if (idx == 8u) {
        start_library_rescan(app, true, false);
        return;
    }
    if (idx == 9u) {
        if (app->bench_active) {
            atomic_store(&app->bench_cancel, true);
            snprintf(app->bench_status_text, sizeof(app->bench_status_text), "正在取消测试...");
            update_settings(app);
        } else {
            start_benchmark(app);
        }
        return;
    }
    if (idx == 10u)
        open_sysinfo_page(app);
    else if (idx == 11u)
        open_guide(app);
}

void settings_ui(sonix_app_t *app)
{
    epass_setting_dialog_init(app->platform.width,app->platform.height,
        app->font_body,app->font_mini,&app->setting_edit_overlay,&app->setting_edit_title,
        &app->setting_edit_value,&app->setting_edit_desc);
}
