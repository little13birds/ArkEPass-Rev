#pragma once
#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Optional local UTF-8 sidecar. No file access or allocation on the frame path. */
enum { SRT_LIMIT = 4096, SRT_BYTES = 256 * 1024 };
typedef struct {
    unsigned count;
    struct {
        uint32_t start, end, offset;
    } cue[SRT_LIMIT];
    char text[];
} vp_subtitles_t;

static int srt_time(const char *s, uint32_t *out)
{
    for (int i = 0; i < 12; i++) {
        if (!s[i])
            return 0;
        if (i == 2 || i == 5) {
            if (s[i] != ':')
                return 0;
        } else if (i == 8) {
            if (s[i] != ',' && s[i] != '.')
                return 0;
        } else if (!isdigit((unsigned char)s[i]))
            return 0;
    }
    if (s[3] > '5' || s[6] > '5')
        return 0;
    unsigned h = (s[0] - '0') * 10 + s[1] - '0', m = (s[3] - '0') * 10 + s[4] - '0';
    unsigned sec = (s[6] - '0') * 10 + s[7] - '0';
    *out = ((h * 60 + m) * 60 + sec) * 1000 + (s[9] - '0') * 100 + (s[10] - '0') * 10 + s[11] - '0';
    return 1;
}

static vp_subtitles_t *srt_load(const char *movie)
{
    const char *dot = strrchr(movie, '.');
    if (!dot || strlen(movie) >= 4090)
        return NULL;
    char path[4096];
    snprintf(path, sizeof path, "%.*s.srt", (int)(dot - movie), movie);
    FILE *f = fopen(path, "rb");
    if (!f) {
        strcpy(path + (dot - movie), ".SRT");
        f = fopen(path, "rb");
    }
    if (!f)
        return NULL;
    vp_subtitles_t *t = NULL;
    if (fseek(f, 0, SEEK_END))
        goto done;
    long size = ftell(f);
    if (size <= 0 || size > SRT_BYTES || fseek(f, 0, SEEK_SET))
        goto done;
    t = malloc(sizeof *t + (size_t)size + 1);
    if (!t)
        goto done;
    t->count = 0;
    if (fread(t->text, 1, (size_t)size, f) != (size_t)size)
        goto done;
    t->text[size] = 0;
    char *line = t->text;
    if (size >= 3 && !memcmp(line, "\xef\xbb\xbf", 3))
        line += 3;
    while (*line && t->count < SRT_LIMIT) {
        char *next = strchr(line, '\n');
        if (!next)
            break;
        *next++ = 0;
        uint32_t a, b;
        char *arrow = strstr(line, "-->");
        if (!arrow || !srt_time(line, &a) || arrow - line < 12) {
            line = next;
            continue;
        }
        arrow += 3;
        while (*arrow == ' ' || *arrow == '\t')
            ++arrow;
        if (!srt_time(arrow, &b) || a >= b || (t->count && a < t->cue[t->count - 1].start)) {
            line = next;
            continue;
        }
        char *text = next, *w = next;
        int rows = 0;
        line = next;
        while (*line) {
            char *end = strchr(line, '\n');
            if (!end)
                end = line + strlen(line);
            next = *end ? end + 1 : end;
            if (end > line && end[-1] == '\r')
                --end;
            if (end == line) {
                line = next;
                break;
            }
            if (rows < 2 && end - line <= 256) {
                if (rows++)
                    *w++ = '\n';
                memmove(w, line, (size_t)(end - line));
                w += end - line;
            }
            line = next;
        }
        if (w == text)
            continue;
        *w = 0;
        unsigned i = t->count++;
        t->cue[i].start = a;
        t->cue[i].end = b;
        t->cue[i].offset = (uint32_t)(text - t->text);
    }
done:
    fclose(f);
    if (t && !t->count) {
        free(t);
        t = NULL;
    }
    return t;
}

static const char *srt_at(const vp_subtitles_t *t, uint32_t ms)
{
    unsigned lo = 0, hi = t ? t->count : 0;
    while (lo < hi) {
        unsigned mid = lo + (hi - lo) / 2;
        if (t->cue[mid].start <= ms)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo && ms < t->cue[lo - 1].end ? t->text + t->cue[lo - 1].offset : NULL;
}
