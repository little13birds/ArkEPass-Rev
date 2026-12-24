#define _POSIX_C_SOURCE 200809L
#include "sonix_app.h"

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

static void append_detail_line(char *dst, size_t cap, size_t *pos, const char *key, const char *val)
{
    if (!val || !val[0] || *pos >= cap)
        return;
    int n = snprintf(dst + *pos, cap - *pos, "%s%s:  %s", *pos ? "\n" : "", key, val);
    if (n > 0)
        *pos += ((size_t)n < cap - *pos) ? (size_t)n : (cap - *pos - 1);
}

void populate_details(sonix_app_t *app, const char *file, const sonix_tags_t *tags,
                      unsigned duration_sec)
{
    char text[2048];
    size_t pos = 0;
    text[0] = '\0';

    epass_cue_ref_t ref;
    bool virtual_track = epass_cue_ref_resolve(file, &ref);
    const char *media = virtual_track ? ref.audio : file;
    bool cue_current = !app->recording_session && app->cue &&
                       !strcmp(app->cue_path, file);
    bool whole = !virtual_track && (tags->cue_whole || cue_current);

    char title[128];
    music_display_title(file, tags, title, sizeof(title));
    append_detail_line(text, sizeof(text), &pos, "标题", title);
    char buf[128];
    if (virtual_track || whole) {
        append_detail_line(text, sizeof(text), &pos, "播放对象",
                           whole ? "CUE 全轨播放" : "CUE 逻辑分轨");
        if (cue_current)
            append_detail_line(text, sizeof(text), &pos, "当前视图",
                               app->cue_full_view ? "全轨视图" : "单曲视图");
        if (virtual_track) {
            snprintf(buf, sizeof buf, "%02u", ref.number);
            append_detail_line(text, sizeof(text), &pos, "CUE 分轨", buf);
            unsigned start = epass_cue_ms(ref.start_frame);
            unsigned end = ref.end_frame ? epass_cue_ms(ref.end_frame) : 0;
            if (!end && cue_current)
                end = atomic_load(&app->audio.source_duration_ms);
            char end_text[32] = "文件末尾";
            if (end > start)
                snprintf(end_text, sizeof end_text, "%02u:%02u.%03u",
                         end / 60000, end / 1000 % 60, end % 1000);
            snprintf(buf, sizeof buf, "%02u:%02u.%03u – %s",
                     start / 60000, start / 1000 % 60, start % 1000, end_text);
            append_detail_line(text, sizeof(text), &pos, "原文件区间", buf);
            append_detail_line(text, sizeof(text), &pos, "CUE 文件", ref.cue);
        } else {
            char cue[1024];
            if (cue_current) {
                snprintf(buf, sizeof buf, "%zu", app->cue->count);
                append_detail_line(text, sizeof(text), &pos, "分轨数量", buf);
                if (app->cue_chapter < app->cue->count) {
                    const epass_cue_track_t *track = &app->cue->tracks[app->cue_chapter];
                    snprintf(buf, sizeof buf, "%02u %.100s", track->number, track->title);
                    append_detail_line(text, sizeof(text), &pos, "当前分轨", buf);
                }
                append_detail_line(text, sizeof(text), &pos, "CUE 文件", app->cue_document);
            } else if (epass_cue_find_for_audio(file, cue, sizeof cue)) {
                append_detail_line(text, sizeof(text), &pos, "CUE 文件", cue);
            }
        }
    }
    append_detail_line(text, sizeof(text), &pos, "艺人", tags->artist);
    append_detail_line(text, sizeof(text), &pos, "专辑艺人", tags->album_artist);
    append_detail_line(text, sizeof(text), &pos, "专辑", tags->album);
    append_detail_line(text, sizeof(text), &pos, "流派", tags->genre);

    if (tags->year > 0) {
        snprintf(buf, sizeof(buf), "%d", tags->year);
        append_detail_line(text, sizeof(text), &pos, "年份", buf);
    }
    if (tags->track_number > 0 && !virtual_track && !whole) {
        snprintf(buf, sizeof(buf), "%d", tags->track_number);
        append_detail_line(text, sizeof(text), &pos, "音轨", buf);
    }
    if (tags->disc_number > 0) {
        snprintf(buf, sizeof(buf), "%d", tags->disc_number);
        append_detail_line(text, sizeof(text), &pos, "碟号", buf);
    }
    if (duration_sec > 0) {
        snprintf(buf, sizeof(buf), "%02u:%02u", duration_sec / 60u, duration_sec % 60u);
        append_detail_line(text, sizeof(text), &pos, "时长", buf);
    }

    char fmt[64], br[32];
    unsigned media_duration = duration_sec;
    if (virtual_track)
        media_duration = cue_current ? atomic_load(&app->audio.source_duration_ms) / 1000u : 0;
    music_track_format_info(media, media_duration, fmt, sizeof(fmt), br, sizeof(br));
    append_detail_line(text, sizeof(text), &pos, "音频格式", fmt);
    append_detail_line(text, sizeof(text), &pos, virtual_track ? "原文件平均码率" : "平均码率", br);

    if (tags->has_rg) {
        snprintf(buf, sizeof(buf), "%.2f dB (峰值 %.2f)", tags->rg_gain_db, tags->rg_peak);
        append_detail_line(text, sizeof(text), &pos, "回放增益", buf);
    }

    struct stat st;
    if (stat(media, &st) == 0 && st.st_size > 0) {
        snprintf(buf, sizeof(buf), "%.1f MB", (double)st.st_size / (1024.0 * 1024.0));
        append_detail_line(text, sizeof(text), &pos, virtual_track ? "原文件大小" : "文件大小", buf);
    }
    append_detail_line(text, sizeof(text), &pos, virtual_track ? "原音频文件" : "文件路径", media);

    app->details_is_sysinfo = false;
    if (app->details_hdr_label)
        lv_label_set_text(app->details_hdr_label, "歌曲详情");
    lv_label_set_text(app->details_text, text);
    lv_obj_scroll_to_y(app->details_list, 0, LV_ANIM_OFF);
}

void populate_sysinfo(sonix_app_t *app)
{
    char text[2048];
    size_t pos = 0;
    text[0] = '\0';
    char buf[128];

    unsigned rate = atomic_load(&app->audio.pcm_rate);
    unsigned bits = atomic_load(&app->audio.pcm_bits);
    bool f16 = atomic_load(&app->audio.force_16bit);
    if (bits > 0 && rate > 0) {
        if (rate % 1000u == 0)
            snprintf(buf, sizeof(buf), "TinyALSA %u bit / %u kHz%s",
                     bits, rate / 1000u, f16 ? " (强制16位)" : "");
        else
            snprintf(buf, sizeof(buf), "TinyALSA %u bit / %.1f kHz%s",
                     bits, (double)rate / 1000.0, f16 ? " (强制16位)" : "");
    } else {
        snprintf(buf, sizeof(buf), "空闲 (%s)", f16 ? "强制16位" : "24位优先");
    }
    append_detail_line(text, sizeof(text), &pos, "硬件输出", buf);

    unsigned fill = atomic_load(&app->audio.ring_fill_pct);
    snprintf(buf, sizeof(buf), "%u%%", fill);
    append_detail_line(text, sizeof(text), &pos, "解码缓冲", buf);

    snprintf(buf, sizeof(buf), "等候 %u / 欠载 %u / 恢复 %u",
             atomic_load(&app->audio.decode_waits),
             atomic_load(&app->audio.writes_epipe),
             atomic_load(&app->audio.recov_count));
    append_detail_line(text, sizeof(text), &pos, "音频状态", buf);

    snprintf(buf, sizeof(buf), "%u 块 / %u ms (峰值 %.1f ms)",
             atomic_load(&app->audio.decode_blocks),
             atomic_load(&app->audio.decode_ms),
             (double)atomic_load(&app->audio.decode_max_us) / 1000.0);
    append_detail_line(text, sizeof(text), &pos, "解码耗时", buf);

    FILE *fp = fopen("/proc/stat", "r");
    if (fp) {
        char line[256];
        if (fgets(line, sizeof(line), fp)) {
            unsigned long long u = 0, n = 0, s = 0, id = 0, io = 0, irq = 0, sirq = 0;
            if (sscanf(line, "cpu %llu %llu %llu %llu %llu %llu %llu",
                       &u, &n, &s, &id, &io, &irq, &sirq) >= 4) {
                uint64_t idle = id + io;
                uint64_t total = u + n + s + idle + irq + sirq;
                if (app->prev_cpu_total > 0 && total > app->prev_cpu_total) {
                    uint64_t dt = total - app->prev_cpu_total;
                    uint64_t di = idle - app->prev_cpu_idle;
                    app->prev_cpu_pct = (int)(((dt - di) * 100u) / dt);
                }
                app->prev_cpu_total = total;
                app->prev_cpu_idle = idle;
            }
        }
        fclose(fp);
    }
    snprintf(buf, sizeof(buf), "%d%%", app->prev_cpu_pct);
    append_detail_line(text, sizeof(text), &pos, "CPU 占用", buf);

    unsigned long mem_total = 0, mem_avail = 0, mem_free = 0, buffers = 0, cached = 0;
    fp = fopen("/proc/meminfo", "r");
    if (fp) {
        char line[128];
        while (fgets(line, sizeof(line), fp)) {
            unsigned long v = 0;
            if (sscanf(line, "MemTotal: %lu kB", &v) == 1) mem_total = v;
            else if (sscanf(line, "MemAvailable: %lu kB", &v) == 1) mem_avail = v;
            else if (sscanf(line, "MemFree: %lu kB", &v) == 1) mem_free = v;
            else if (sscanf(line, "Buffers: %lu kB", &v) == 1) buffers = v;
            else if (sscanf(line, "Cached: %lu kB", &v) == 1) cached = v;
        }
        fclose(fp);
    }
    if (mem_avail == 0)
        mem_avail = mem_free + buffers + cached;
    if (mem_total > 0) {
        unsigned long used = mem_total > mem_avail ? mem_total - mem_avail : 0;
        snprintf(buf, sizeof(buf), "%.1f / %.1f MB (%lu%%)",
                 (double)used / 1024.0, (double)mem_total / 1024.0,
                 (used * 100ul) / mem_total);
        append_detail_line(text, sizeof(text), &pos, "内存占用", buf);
    }

    snprintf(buf, sizeof(buf), "总 %llu 帧 / 峰值 %llu ms / 超35ms %llu",
             app->ui_ticks, app->ui_max_ms, app->ui_over35);
    append_detail_line(text, sizeof(text), &pos, "UI 渲染", buf);

    lv_label_set_text(app->details_text, text);
}

void open_sysinfo_page(sonix_app_t *app)
{
    app->details_is_sysinfo = true;
    app->last_sysinfo_ms = now_ms();
    if (app->details_hdr_label)
        lv_label_set_text(app->details_hdr_label, "系统信息");
    populate_sysinfo(app);
    lv_obj_scroll_to_y(app->details_list, 0, LV_ANIM_OFF);
    app->details_return = app->page;
    nav_push_current(app, NULL);
    show_page(app, PAGE_DETAILS);
}

void open_details_for_path(sonix_app_t *app, const char *path)
{
    sonix_tags_t tags = {0};
    ssize_t idx = music_library_find_path(&app->library, path);
    if (idx >= 0)
        music_library_copy_track(&app->library, (size_t)idx, NULL, 0, &tags);
    if (!tags.has_tags)
        sonix_tags_read(path, &tags);

    char current[1024];
    bool is_current = music_audio_current_path(&app->audio, current, sizeof(current)) &&
                      !strcmp(current, path);
    unsigned duration=is_current ? atomic_load(&app->audio.duration) : 0;
    epass_cue_ref_t ref;
    if (!duration && epass_cue_ref_resolve(path,&ref) && ref.end_frame>ref.start_frame)
        duration=(ref.end_frame-ref.start_frame+74)/75;
    populate_details(app,path,&tags,duration);
    app->details_return = app->page;
    nav_push_current(app, NULL);
    show_page(app, PAGE_DETAILS);
}

void open_details_page(sonix_app_t *app)
{
    char path[1024];
    if (!music_audio_current_path(&app->audio, path, sizeof(path))) {
        notify("当前无播放歌曲");
        return;
    }
    open_details_for_path(app, path);
}

void details_ui(sonix_app_t *app)
{
    app->details_page = box(lv_screen_active(), 0, 0, app->platform.width,
                            app->platform.height, 0, EPASS_COL_BG_LIST);
    lv_obj_t *hdr = box(app->details_page, 0, 0, app->platform.width, sy(app, 48), 0, EPASS_COL_HEADER);
    app->details_hdr_label = label(hdr, app->font_large, EPASS_COL_TEXT, sx(app, 14), sy(app, 6),
                                   sx(app, 220), sy(app, 36), "歌曲详情");
    lv_obj_t *hint = label(hdr, app->font_mini, EPASS_COL_MUTED, sx(app, 236), sy(app, 14),
                           sx(app, 110), sy(app, 24), "3 / 4 返回");
    lv_obj_set_style_text_align(hint, LV_TEXT_ALIGN_RIGHT, 0);

    app->details_list = box(app->details_page, sx(app, 20), sy(app, 62),
                            sx(app, 320), sy(app, 564), 0, EPASS_COL_BG_LIST);
    lv_obj_add_flag(app->details_list, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(app->details_list, LV_DIR_VER);

    app->details_text = lv_label_create(app->details_list);
    lv_obj_set_pos(app->details_text, 0, 0);
    lv_obj_set_width(app->details_text, sx(app, 312));
    lv_label_set_long_mode(app->details_text, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_line_space(app->details_text, sy(app, 6), 0);
    font(app->details_text, app->font_mini, EPASS_COL_TEXT);
    lv_label_set_text(app->details_text, "");

    lv_obj_add_flag(app->details_page, LV_OBJ_FLAG_HIDDEN);
}
