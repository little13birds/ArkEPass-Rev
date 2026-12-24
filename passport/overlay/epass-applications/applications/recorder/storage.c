#define _POSIX_C_SOURCE 200809L
#include "recorder.h"
#include "epass_storage.h"
#include "epass_cue.h"
#include <dirent.h>
#include <glob.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

_Static_assert(sizeof(Header) == 44, "PCM header layout");
static unsigned next_id = 1;
static void path_for(char *path, unsigned id, const char *ext)
{
    snprintf(path, 128, REC_DIR "/REC_%04u.%s", id, ext);
}

static _Thread_local char last_storage_err[96];

const char *storage_last_error(void)
{
    return last_storage_err[0] ? last_storage_err : "检查 SD 卡和可用空间";
}

static void set_storage_err(const char *msg, int err)
{
    if (err > 0)
        snprintf(last_storage_err, sizeof last_storage_err, "%s (%d)", msg, err);
    else
        snprintf(last_storage_err, sizeof last_storage_err, "%s", msg);
}

bool card_ready(void)
{
#ifndef REC_TEST
    FILE *mounts = NULL;
    for (int i = 0; i < 3; ++i) {
        mounts = fopen("/proc/mounts", "r");
        if (mounts || errno != EINTR)
            break;
    }
    if (!mounts) {
        set_storage_err("无法读取挂载信息", errno);
        return false;
    }
    char line[512], mp[256];
    bool mounted = false;
    while (fgets(line, sizeof line, mounts)) {
        if (sscanf(line, "%*s %255s", mp) == 1 && strcmp(mp, "/sd") == 0) {
            mounted = true;
            break;
        }
    }
    fclose(mounts);
    if (!mounted) {
        set_storage_err("SD 卡未挂载", 0);
        return false;
    }
#endif
    struct stat st;
    if (stat(REC_DIR, &st) == 0) {
        if (!S_ISDIR(st.st_mode)) {
            set_storage_err("录音目录异常", 0);
            return false;
        }
        return true;
    }
    if (mkdir(REC_DIR, 0755) == 0 || errno == EEXIST)
        return true;
    set_storage_err(errno == EROFS ? "SD 卡只读，无法创建目录" : "无法创建录音目录", errno);
    return false;
}

bool battery_critical(void)
{
    glob_t entries = {0};
    if (glob("/sys/class/power_supply/*/type", 0, NULL, &entries))
        return false;
    bool low = false;
    for (size_t i = 0; i < entries.gl_pathc; i++) {
        char path[320], value[32];
        const char *attrs[] = {"type", "status", "capacity"};
        const char *expected[] = {"Battery", "Discharging"};
        const char *name = entries.gl_pathv[i];
        int len = (int)strlen(name) - 4;
        if (len <= 0 || len > 300)
            continue;
        for (int j = 0; j < 3; ++j) {
            snprintf(path, sizeof path, "%.*s%s", len, name, attrs[j]);
            FILE *f = fopen(path, "r");
            if (!f) break;
            int valid = fscanf(f, "%31s", value);
            fclose(f);
            if (valid != 1 || (j < 2 && strcmp(value, expected[j]))) break;
            if (j == 2) {
                char *end;
                long percent = strtol(value, &end, 10);
                low = !*end && percent >= 0 && percent <= 3;
            }
        }
        if (low) break;
    }
    globfree(&entries);
    return low;
}

unsigned remaining(int rate)
{
    struct statvfs info;
    if (!card_ready())
        return 0;
    int rc;
    do {
        rc = statvfs(REC_DIR, &info);
    } while (rc != 0 && errno == EINTR);
    if (rc != 0) {
        set_storage_err("无法读取 SD 空间", errno);
        return 0;
    }
    uint64_t unit = info.f_frsize ? (uint64_t)info.f_frsize : (uint64_t)info.f_bsize;
    if (!unit) {
        set_storage_err("SD 块大小异常", 0);
        return 0;
    }
    uint64_t bytes = (uint64_t)info.f_bavail * unit;
    const uint64_t reserve = 4u * 1024 * 1024;
    if (bytes <= reserve) {
        set_storage_err("SD 剩余空间不足 4MB", 0);
        return 0;
    }
    uint64_t secs = (bytes - reserve) / (rate * 2);
    return secs > UINT32_MAX ? UINT32_MAX : (unsigned)secs;
}

void load_settings(Settings *settings)
{
    *settings = presets[1];
    FILE *f = fopen(REC_DIR "/.settings", "r");
    if (!f)
        return;
    Settings saved = presets[1];
    bool ok = true;
    for (int i = 0; i < OPTION_COUNT; i++) {
        int rc = fscanf(f, "%d", &saved.value[i]);
        if (i == PREROLL && rc == EOF && feof(f))
            break; /* v1 had 11 fields */
        if (rc != 1 || saved.value[i] < 0 || saved.value[i] >= counts[i]) {
            ok = false;
            break;
        }
    }
    fclose(f);
    if (ok)
        *settings = saved;
}

void save_settings(const Settings *settings)
{
    if (!card_ready())
        return;
    char data[OPTION_COUNT * 12];
    size_t used = 0;
    for (int i = 0; i < OPTION_COUNT; ++i) {
        int n = snprintf(data + used, sizeof data - used, "%d\n", settings->value[i]);
        if (n < 0 || (size_t)n >= sizeof data - used)
            return;
        used += (size_t)n;
    }
    if (!epass_replace_file(REC_DIR "/.settings", data, used))
        fprintf(stderr, "recorder: could not save settings\n");
}

static bool checkpoint(Writer *w)
{
    unsigned bytes = w->samples * 2;
    Header h = {"RIFF",  bytes + 36,  "WAVEfmt ", 16, 1,      1,
                w->rate, w->rate * 2, 2,          16, "data", bytes};
    if (fflush(w->file) != 0) {
        set_storage_err("刷新录音缓冲失败", errno);
        return false;
    }
    ssize_t written;
    do {
        written = pwrite(fileno(w->file), &h, sizeof h, 0);
    } while (written < 0 && errno == EINTR);
    if (written != (ssize_t)sizeof h) {
        set_storage_err("写入录音文件头失败", errno);
        return false;
    }
    int s;
    do {
        s = fsync(fileno(w->file));
    } while (s != 0 && errno == EINTR);
    if (s != 0) {
        set_storage_err("同步 SD 写入失败", errno);
        return false;
    }
    return true;
}

bool begin_file(Writer *w, unsigned rate)
{
    last_storage_err[0] = '\0';
    if (!remaining(rate))
        return false;
    char path[128];
    while (next_id < 1000000000) {
        unsigned id = next_id++;
        path_for(path, id, "wav");
        if (!access(path, F_OK))
            continue;
        path_for(path, id, "part");
        int fd;
        do {
            fd = open(path, O_CREAT | O_EXCL | O_RDWR, 0644);
        } while (fd < 0 && errno == EINTR);
        if (fd < 0) {
            if (errno == EEXIST)
                continue;
            set_storage_err(errno == EROFS ? "SD 卡只读，无法建档" : "创建录音文件失败", errno);
            return false;
        }
        FILE *f = fdopen(fd, "wb+");
        if (!f) {
            set_storage_err("打开录音文件失败", errno);
            close(fd);
            unlink(path);
            return false;
        }
        *w = (Writer){f, id, 0, rate};
        if (checkpoint(w) && !fseeko(f, sizeof(Header), SEEK_SET))
            return true;
        if (!last_storage_err[0])
            set_storage_err("定位录音文件失败", errno);
        fclose(f);
        w->file = NULL;
        unlink(path);
        return false;
    }
    set_storage_err("录音编号已满", 0);
    return false;
}

bool append_file(Writer *w, const int16_t *data, unsigned n)
{
    unsigned before = w->samples;
    if (fwrite(data, 2, n, w->file) != n)
        return false;
    w->samples += n;
    if (before / (w->rate * 5) != w->samples / (w->rate * 5))
        return checkpoint(w) && remaining(w->rate) > 0;
    return true;
}

bool finish_file(Writer *w, bool discard)
{
    if (!w->file)
        return true;
    char from[128], to[128];
    path_for(from, w->id, "part");
    path_for(to, w->id, "wav");
    bool ok = discard || (!ferror(w->file) && checkpoint(w));
    if (fclose(w->file))
        ok = false;
    w->file = NULL;
    if (discard || !w->samples)
        return !unlink(from) && ok;
    return ok && access(to, F_OK) != 0 && errno == ENOENT && rename(from, to) == 0;
}

static bool valid_header(const Header *h)
{
    return !memcmp(h->riff, "RIFF", 4) && !memcmp(h->wave, "WAVEfmt ", 8) &&
           !memcmp(h->data, "data", 4) && h->pcm == 1 && h->channels == 1 && h->bits == 16 &&
           (h->rate == 16000 || h->rate == 32000 || h->rate == 44100 || h->rate == 48000);
}

static bool has_wav_ext(const char *name)
{
    size_t len = strlen(name);
    if (len < 5 || len >= 64 || name[0] == '.')
        return false;
    if (strchr(name, '/') || strchr(name, '\\'))
        return false;
    const char *ext = name + len - 4;
    return (ext[0] == '.') &&
           (ext[1] == 'w' || ext[1] == 'W') &&
           (ext[2] == 'a' || ext[2] == 'A') &&
           (ext[3] == 'v' || ext[3] == 'V');
}

void clip_display_name(const Clip *clip, char *out, size_t cap)
{
    if (!out || !cap)
        return;
    if (clip && clip->name[0])
        snprintf(out, cap, "%s", clip->name);
    else if (clip)
        snprintf(out, cap, "REC_%04u.wav", clip->id);
    else
        out[0] = '\0';
}

static void clip_file_path(const Clip *clip, char *out, size_t cap)
{
    char name[64];
    clip_display_name(clip, name, sizeof name);
    snprintf(out, cap, REC_DIR "/%s", name);
}

void clip_marks_path(const Clip *clip, char *out, size_t cap)
{
    char name[64];
    clip_display_name(clip, name, sizeof name);
    char *dot = strrchr(name, '.');
    if (dot)
        *dot = '\0';
    snprintf(out, cap, REC_DIR "/%s.marks", name);
}

bool clip_name_normalize(const char *raw, char *out, size_t cap)
{
    if (!raw || !out || cap < 8)
        return false;
    while (*raw == ' ' || *raw == '\t' || *raw == '\r' || *raw == '\n')
        ++raw;
    size_t len = strlen(raw);
    while (len > 0 && (raw[len - 1] == ' ' || raw[len - 1] == '\t' ||
                       raw[len - 1] == '\r' || raw[len - 1] == '\n'))
        --len;
    if (len == 0 || len >= 59 || raw[0] == '.')
        return false;
    for (size_t i = 0; i < len; ++i) {
        unsigned char ch = (unsigned char)raw[i];
        if (ch < 0x20 || ch == '/' || ch == '\\' || ch == ':' ||
            ch == '*' || ch == '?' || ch == '"' || ch == '<' ||
            ch == '>' || ch == '|')
            return false;
    }
    bool ends_wav = len >= 4 &&
                    raw[len - 4] == '.' &&
                    (raw[len - 3] == 'w' || raw[len - 3] == 'W') &&
                    (raw[len - 2] == 'a' || raw[len - 2] == 'A') &&
                    (raw[len - 1] == 'v' || raw[len - 1] == 'V');
    if (ends_wav) {
        if (len == 4 || len >= cap || len >= 64)
            return false;
        memcpy(out, raw, len);
        out[len] = '\0';
        return has_wav_ext(out);
    }
    int n = snprintf(out, cap, "%.*s.wav", (int)len, raw);
    return n > 0 && (size_t)n < cap && has_wav_ext(out);
}

static void clip_cue_path(const Clip *clip,char *out,size_t cap)
{
    clip_marks_path(clip,out,cap);
    char *ext=strrchr(out,'.');
    if (ext) strcpy(ext,".cue");
}

unsigned read_clip_marks(const Clip *clip,unsigned *out,unsigned cap)
{
    char path[160];
    clip_file_path(clip,path,sizeof path);
    uint32_t ms=clip->rate ? (uint32_t)((uint64_t)clip->samples*1000/clip->rate) : 0;
    return epass_cue_recording_load(path,ms,out,cap);
}

bool write_clip_cue(const Clip *clip,const unsigned *ms,unsigned count)
{
    char path[160];
    clip_file_path(clip,path,sizeof path);
    return epass_cue_recording_save(path,ms,count);
}

void discard_clip_cue(const Clip *clip)
{
    char path[160];
    clip_file_path(clip,path,sizeof path);
    epass_cue_recording_discard(path);
}

unsigned count_clip_marks(const Clip *clip)
{
    unsigned ms[128];
    return read_clip_marks(clip,ms,128);
}

FILE *open_clip(Clip *clip)
{
    char path[160];
    clip_file_path(clip, path, sizeof path);
    FILE *f = fopen(path, "rb");
    if (!f)
        return NULL;
    Header h;
    struct stat st;
    if (fread(&h, 1, sizeof h, f) != sizeof h || !valid_header(&h) || !h.bytes ||
        fstat(fileno(f), &st) || st.st_size != (off_t)h.bytes + 44 || h.bytes % 2) {
        fclose(f);
        return NULL;
    }
    clip->rate = h.rate;
    clip->samples = h.bytes / 2;
    return f;
}

static unsigned parse_id(const char *name, const char *ext)
{
    unsigned id;
    char expected[64];
    if (sscanf(name, "REC_%9u", &id) != 1 || !id)
        return 0;
    snprintf(expected, sizeof expected, "REC_%04u.%s", id, ext);
    return strcmp(expected, name) == 0 ? id : 0;
}

unsigned recover(void)
{
    unsigned recovered = 0;
    if (!card_ready())
        return 0;
    DIR *dir = opendir(REC_DIR);
    if (!dir)
        return 0;
    struct dirent *entry;
    while ((entry = readdir(dir))) {
        unsigned id = parse_id(entry->d_name, "wav");
        if (id >= next_id)
            next_id = id + 1;
        id = parse_id(entry->d_name, "part");
        if (!id)
            continue;
        if (id >= next_id)
            next_id = id + 1;
        char path[128];
        path_for(path, id, "part");
        FILE *f = fopen(path, "rb+");
        if (!f)
            continue;
        Header h;
        struct stat st;
        if (fread(&h, 1, 44, f) == 44 && valid_header(&h) && !fstat(fileno(f), &st) &&
            st.st_size >= 44 && st.st_size <= UINT32_MAX && !(st.st_size % 2)) {
            Writer w = {f, id, (st.st_size - 44) / 2, h.rate};
            if (finish_file(&w, false) && st.st_size > 44)
                ++recovered;
        } else
            fclose(f);
    }
    closedir(dir);
    return recovered;
}

static int newest_first(const void *a, const void *b)
{
    const Clip *ca = a;
    const Clip *cb = b;
    if (ca->id && cb->id)
        return (int)cb->id - (int)ca->id;
    if (ca->id != cb->id)
        return cb->id ? 1 : -1;
    return strcmp(ca->name, cb->name);
}

int list_files(Clip **clips)
{
    free(*clips);
    *clips = NULL;
    DIR *dir = opendir(REC_DIR);
    if (!dir)
        return 0;
    int n = 0;
    struct dirent *entry;
    while ((entry = readdir(dir))) {
        if (!has_wav_ext(entry->d_name))
            continue;
        struct stat st;
        if (fstatat(dirfd(dir), entry->d_name, &st, AT_SYMLINK_NOFOLLOW) != 0 ||
            !S_ISREG(st.st_mode))
            continue;
        Clip clip = {.id = parse_id(entry->d_name, "wav")};
        size_t nlen = strlen(entry->d_name);
        memcpy(clip.name, entry->d_name, nlen + 1);
        FILE *f = open_clip(&clip);
        if (!f)
            continue;
        fclose(f);
        clip.marks = count_clip_marks(&clip);
        if (n % 64 == 0) {
            Clip *more = realloc(*clips, (n + 64) * sizeof(Clip));
            if (!more)
                break;
            *clips = more;
        }
        (*clips)[n++] = clip;
    }
    closedir(dir);
    if (n)
        qsort(*clips, n, sizeof(Clip), newest_first);
    return n;
}

bool rename_clip(const Clip *clip, const char *new_raw, char *out_name, size_t out_cap)
{
    if (!clip)
        return false;
    char old_name[64], new_name[64];
    clip_display_name(clip, old_name, sizeof old_name);
    if (!has_wav_ext(old_name) || !clip_name_normalize(new_raw, new_name, sizeof new_name))
        return false;
    if (strcmp(old_name, new_name) == 0) {
        if (out_name && out_cap)
            snprintf(out_name, out_cap, "%s", new_name);
        return true;
    }
    char old_wav[160], new_wav[160], old_marks[160], new_marks[160], old_cue[160], new_cue[160];
    Clip dst = {.id = 0};
    snprintf(dst.name, sizeof dst.name, "%s", new_name);
    clip_file_path(clip, old_wav, sizeof old_wav);
    clip_file_path(&dst, new_wav, sizeof new_wav);
    clip_marks_path(clip, old_marks, sizeof old_marks);
    clip_marks_path(&dst, new_marks, sizeof new_marks);
    clip_cue_path(clip,old_cue,sizeof old_cue);
    clip_cue_path(&dst,new_cue,sizeof new_cue);
    unsigned ms[128], nmarks=read_clip_marks(clip,ms,128);
    bool has_cue=access(old_cue,F_OK)==0;
    if (strcasecmp(old_cue,new_cue) && access(new_cue,F_OK)==0) {errno=EEXIST;return false;}

    struct stat st;
    if (lstat(old_wav, &st) != 0 || !S_ISREG(st.st_mode))
        return false;
    if (strcasecmp(old_name, new_name) != 0 && lstat(new_wav, &st) == 0) {
        errno = EEXIST;
        return false;
    }
    if (rename(old_wav, new_wav) != 0)
        return false;
    if (lstat(old_marks, &st) == 0 && S_ISREG(st.st_mode)) {
        if (rename(old_marks, new_marks) != 0) {
            (void)rename(new_wav, old_wav);
            return false;
        }
    }
    if (has_cue) {
        if (!write_clip_cue(&dst,ms,nmarks)) {
            (void)rename(new_marks,old_marks);
            (void)rename(new_wav,old_wav);
            return false;
        }
        if (strcasecmp(old_cue,new_cue)) (void)unlink(old_cue);
    }
    if (out_name && out_cap)
        snprintf(out_name, out_cap, "%s", new_name);
    return true;
}

bool delete_clip_file(const Clip *clip)
{
    if (!clip)
        return false;
    char wav[160], marks[160];
    clip_file_path(clip, wav, sizeof wav);
    if (unlink(wav) != 0)
        return false;
    clip_marks_path(clip, marks, sizeof marks);
    (void)unlink(marks);
    clip_cue_path(clip,marks,sizeof marks);
    (void)unlink(marks);
    return true;
}

bool delete_clip(unsigned id)
{
    Clip clip = {.id = id};
    return delete_clip_file(&clip);
}
