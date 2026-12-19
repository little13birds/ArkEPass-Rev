#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <sys/stat.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "epass_storage.h"

/* A single last-video bookmark on the media card. Never match by name alone. */
typedef struct {
    uint32_t ms;
    long long bytes, modified;
    char name[256];
} vp_bookmark_t;

static inline bool vp_identify(vp_bookmark_t *b, const char *path)
{
    const char *name = strrchr(path, '/');
    struct stat st;
    if (!name || !name[1])
        return false;
    ++name;
    if (strlen(name) >= sizeof b->name || strpbrk(name, "\r\n") || stat(path, &st) ||
        !S_ISREG(st.st_mode))
        return false;
    *b = (vp_bookmark_t){.bytes = st.st_size, .modified = st.st_mtime};
    strcpy(b->name, name);
    return true;
}

static inline bool vp_same_file(const vp_bookmark_t *a, const vp_bookmark_t *b)
{
    return a->name[0] && a->bytes == b->bytes && a->modified == b->modified &&
           !strcmp(a->name, b->name);
}

static inline bool vp_bookmark_save(const char *file, const vp_bookmark_t *b)
{
    char data[384];
    int n = snprintf(data, sizeof data, "VP1 %u %lld %lld\n%s\n", b->ms, b->bytes, b->modified,
                     b->name);
    return n > 0 && (size_t)n < sizeof data && epass_replace_file(file, data, (size_t)n);
}

static inline bool vp_bookmark_read(const char *file, vp_bookmark_t *out)
{
    FILE *f = fopen(file, "rb");
    if (!f)
        return false;
    vp_bookmark_t b = {0};
    char header[112], name[260], extra;
    bool ok =
        fgets(header, sizeof header, f) &&
        sscanf(header, "VP1 %9u %18lld %18lld %c", &b.ms, &b.bytes, &b.modified, &extra) == 3 &&
        b.ms >= 5000 && b.bytes > 0 && fgets(name, sizeof name, f) && strchr(name, '\n') &&
        fgetc(f) == EOF && !ferror(f);
    fclose(f);
    if (!ok)
        return false;
    name[strcspn(name, "\r\n")] = 0;
    if (!*name || strchr(name, '/') || strlen(name) >= sizeof b.name)
        return false;
    strcpy(b.name, name);
    *out = b;
    return true;
}
