#pragma once
#include "resume.h"
#define RECENT_FILE VIDEO_DIR "/.video-recent"
enum { HISTORY_LIMIT = 16 };
typedef struct {
    vp_bookmark_t id;
    unsigned duration, width, height, frame_us;
} vp_seen_t;

typedef struct {
    vp_seen_t rec[HISTORY_LIMIT];
    unsigned count;
    bool dirty;
} vp_history_t;

static int find_seen(const vp_history_t *h, const char *name)
{
    for (unsigned i = 0; i < h->count; i++)
        if (!strcmp(name, h->rec[i].id.name))
            return (int)i;
    return -1;
}

static void history_add(vp_history_t *h, vp_seen_t entry)
{
    int i = find_seen(h, entry.id.name);
    if (i < 0)
        i = h->count < HISTORY_LIMIT ? (int)h->count++ : HISTORY_LIMIT - 1;
    memmove(h->rec + 1, h->rec, (size_t)i * sizeof entry);
    h->rec[0] = entry;
    h->dirty = true;
}

static bool history_save(vp_history_t *h)
{
    if (!h->dirty)
        return true;
    char text[384 * HISTORY_LIMIT];
    size_t used = 0;
    for (unsigned i = 0; i < h->count; i++) {
        const vp_seen_t *r = &h->rec[i];
        int n =
            snprintf(text + used, sizeof text - used, "V1 %lld %lld %u %u %u %u\t%s\n", r->id.bytes,
                     r->id.modified, r->duration, r->width, r->height, r->frame_us, r->id.name);
        if (n < 0 || (size_t)n >= sizeof text - used)
            return false;
        used += n;
    }
    if (!epass_replace_file(RECENT_FILE, text, used))
        return false;
    h->dirty = false;
    return true;
}

static void history_load(vp_history_t *h, const epass_files_t *files)
{
    FILE *f = fopen(RECENT_FILE, "rb");
    if (!f)
        return;
    char line[384];
    for (int i = 0; i < HISTORY_LIMIT && fgets(line, sizeof line, f); i++) {
        char *end = strchr(line, '\n'), *tab = strchr(line, '\t');
        if (!end || !tab || tab >= end)
            break;
        *end = *tab = 0;
        char *name = tab + 1, extra;
        vp_seen_t r = {0};
        if (sscanf(line, "V1 %18lld %18lld %9u %6u %6u %9u%c", &r.id.bytes, &r.id.modified,
                   &r.duration, &r.width, &r.height, &r.frame_us, &extra) != 6 ||
            !*name || strlen(name) >= sizeof r.id.name || find_seen(h, name) >= 0)
            continue;
        for (size_t j = 0; j < files->count; j++) {
            if (strcmp(name, files->names[j]))
                continue;
            char path[sizeof(VIDEO_DIR) + 258];
            snprintf(path, sizeof path, VIDEO_DIR "/%s", files->names[j]);
            vp_bookmark_t actual;
            strcpy(r.id.name, name);
            if (vp_identify(&actual, path) && vp_same_file(&actual, &r.id))
                h->rec[h->count++] = r;
            break;
        }
    }
    fclose(f);
}