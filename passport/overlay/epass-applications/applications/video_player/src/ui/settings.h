#pragma once
#include "epass_storage.h"
#include <stdio.h>
#include <string.h>

enum { END_PAUSE, END_LIST, END_NEXT, END_REPEAT_ALL, END_REPEAT_ONE };
enum { RESUME_ASK, RESUME_AUTO, RESUME_NEVER };
enum {
    OPT_END,
    OPT_RESUME,
    OPT_STEP,
    OPT_ROT,
    OPT_SUBS,
    OPT_COUNT,
    SHOW_HISTORY = OPT_COUNT,
    SHOW_INFO,
    VIDEO_ITEMS
};
typedef struct {
    unsigned char value[OPT_COUNT];
} vp_options_t;
static const int max_choice[] = {END_REPEAT_ONE, RESUME_NEVER, 3, 4, 1};
static const unsigned steps_ms[] = {5000, 10000, 15000, 30000};

static const char *option_name(int index, bool zh)
{
    static const char *const names[][2] = {{"After playback", "播放结束"}, {"Resume", "断点续播"},
                                           {"Seek step", "快进步长"},      {"Rotation", "画面旋转"},
                                           {"Subtitles", "外挂字幕"},      {"Recent", "最近播放"},
                                           {"Details", "视频详情"}};
    return names[index][zh];
}

static const char *option_value(int index, int value, bool zh)
{
    static const char *const labels[][5][2] = {
        {{"Pause at start", "回到开头暂停"},
         {"Return to list", "返回列表"},
         {"Play in order", "顺序播放"},
         {"Loop folder", "目录循环"},
         {"Repeat one", "单片循环"}},
        {{"Ask", "每次询问"}, {"Auto", "自动续播"}, {"Off", "关闭"}},
        {{"5 s", "5 秒"}, {"10 s", "10 秒"}, {"15 s", "15 秒"}, {"30 s", "30 秒"}},
        {{"Auto", "自动"},
         {"0 deg", "原始方向"},
         {"90 deg", "90 度"},
         {"180 deg", "180 度"},
         {"270 deg", "270 度"}},
        {{"Auto", "自动"}, {"Off", "关闭"}}};
    return labels[index][value][zh];
}

static const char *option_help(int index, int value, bool zh)
{
    static const char *const notes[][5][2] = {
        {{"Pause on the first frame", "停在第一帧，按确认重新播放"},
         {"Select the file just played", "播完返回列表，保留当前选择"},
         {"Stop after the last video", "连续播放，播完最后一部返回列表"},
         {"Wrap at the last video", "播完最后一部回到第一部"},
         {"Repeat the current video", "自动重播当前视频"}},
        {{"Ask before resuming", "打开时询问是否续播"},
         {"Resume the last video", "再次打开时从上次退出位置播放"},
         {"Start from the beginning", "清除旧进度，以后都从头播放"}},
        {{"Menu tap or first hold", "菜单点按或全屏长按的起始步长"}},
        {{"Applies on open", "打开视频时应用旋转角度"}},
        {{"Same-name UTF-8 .srt", "同名 UTF-8 .srt，最多两行"}},
        {{"Last 16 videos", "最近看过的 16 部视频"}},
        {{"Selected video", "查看列表中选中的视频"}}};
    return notes[index][index >= OPT_STEP ? 0 : value][zh];
}

/* Versioned bounded single-digit fields. Reject malformed or partial writes as a unit. */
static inline bool options_load(const char *path, vp_options_t *out)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return false;
    char b[10];
    size_t len = fread(b, 1, sizeof b, f);
    bool valid = !ferror(f) &&
                 ((len == 7 && !memcmp(b, "V1 ", 3)) || (len == 8 && !memcmp(b, "V2 ", 3)) ||
                  (len == 9 && !memcmp(b, "V3 ", 3))) &&
                 b[len - 1] == '\n';
    fclose(f);
    if (!valid)
        return false;
    vp_options_t o = {0};
    for (size_t i = 0; i < len - 4; i++) {
        if (b[3 + i] < '0' || b[3 + i] > '0' + max_choice[i])
            return false;
        o.value[i] = b[3 + i] - '0';
    }
    *out = o;
    return true;
}

static inline bool options_save(const char *path, const vp_options_t *o)
{
    char b[] = "V3 00000\n";
    for (int i = 0; i < OPT_COUNT; ++i)
        b[3 + i] += (char)o->value[i];
    return epass_replace_file(path, b, sizeof b - 1);
}
