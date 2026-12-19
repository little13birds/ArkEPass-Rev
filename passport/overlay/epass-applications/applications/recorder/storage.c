#include "recorder.h"
#include "epass_storage.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

_Static_assert(sizeof(Header) == 44, "PCM header layout");
static unsigned next_id = 1;
static void path_for(char *path, unsigned id, const char *ext)
{
    snprintf(path, 128, REC_DIR "/REC_%04u.%s", id, ext);
}

bool card_ready(void)
{
#ifndef REC_TEST
    FILE *mounts = fopen("/proc/mounts", "r");
    if (!mounts)
        return false;
    char line[512];
    bool mounted = false;
    while (fgets(line, sizeof line, mounts))
        if (strstr(line, " /sd "))
            mounted = true;
    fclose(mounts);
    if (!mounted)
        return false;
#endif
    return mkdir(REC_DIR, 0755) == 0 || errno == EEXIST;
}

unsigned remaining(int rate)
{
    struct statvfs info;
    if (!card_ready() || statvfs(REC_DIR, &info))
        return 0;
    uint64_t bytes = (uint64_t)info.f_bavail * info.f_frsize;
    return bytes > 1048576 ? (bytes - 1048576) / (rate * 2) : 0;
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
    return fflush(w->file) == 0 && pwrite(fileno(w->file), &h, sizeof h, 0) == sizeof h &&
           fsync(fileno(w->file)) == 0;
}

bool begin_file(Writer *w, unsigned rate)
{
    if (!remaining(rate))
        return false;
    char path[128];
    while (next_id < 1000000000) {
        unsigned id = next_id++;
        path_for(path, id, "wav");
        if (!access(path, F_OK))
            continue;
        path_for(path, id, "part");
        int fd = open(path, O_CREAT | O_EXCL | O_RDWR, 0644);
        if (fd < 0) {
            if (errno == EEXIST)
                continue;
            return false;
        }
        FILE *f = fdopen(fd, "wb+");
        if (!f) {
            close(fd);
            unlink(path);
            return false;
        }
        *w = (Writer){f, id, 0, rate};
        if (checkpoint(w) && !fseeko(f, sizeof(Header), SEEK_SET))
            return true;
        fclose(f);
        w->file = NULL;
        unlink(path);
        return false;
    }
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

FILE *open_clip(Clip *clip)
{
    char path[128];
    path_for(path, clip->id, "wav");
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
    return (int)((const Clip *)b)->id - (int)((const Clip *)a)->id;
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
        Clip clip = {.id = parse_id(entry->d_name, "wav")};
        if (!clip.id)
            continue;
        FILE *f = open_clip(&clip);
        if (!f)
            continue;
        fclose(f);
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

bool delete_clip(unsigned id)
{
    char path[128];
    path_for(path, id, "wav");
    return unlink(path) == 0;
}
