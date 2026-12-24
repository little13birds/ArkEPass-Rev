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

static inline bool vp_valid_relname(const char *name)
{
    if (!name || !*name || name[0] == '/' || strpbrk(name, "\r\n"))
        return false;
    const char *p = name;
    for (;;) {
        const char *slash = strchr(p, '/');
        size_t len = slash ? (size_t)(slash - p) : strlen(p);
        if (!len || (len == 1 && p[0] == '.') ||
            (len == 2 && p[0] == '.' && p[1] == '.'))
            return false;
        if (!slash)
            return true;
        p = slash + 1;
    }
}

static inline bool vp_identify(vp_bookmark_t *b, const char *path)
{
    struct stat st;
    if (!b || !path)
        return false;
    const char *name = NULL;
#ifdef VIDEO_DIR
    size_t prefix = sizeof(VIDEO_DIR) - 1;
    if (!strncmp(path, VIDEO_DIR, prefix) && path[prefix] == '/')
        name = path + prefix + 1;
#endif
    if (!name) {
        name = strrchr(path, '/');
        if (!name || !name[1])
            return false;
        ++name;
    }
    if (strlen(name) >= sizeof b->name || !vp_valid_relname(name) || stat(path, &st) ||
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
    if (!*name || strlen(name) >= sizeof b.name || !vp_valid_relname(name))
        return false;
    strcpy(b.name, name);
    *out = b;
    return true;
}
