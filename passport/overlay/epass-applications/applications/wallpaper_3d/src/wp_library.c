#define _POSIX_C_SOURCE 200809L
#include "wp_library.h"

#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

static const char *const SCAN_ROOTS[] = {
    "/sd/wallpaper",
    "/sd/wallpapers",
    "/mnt/sdcard/wallpaper",
};

static bool has_suffix_ci(const char *s, const char *suf)
{
    size_t ls = strlen(s), lq = strlen(suf);
    return ls >= lq && strcasecmp(s + ls - lq, suf) == 0;
}

static bool contains_ci(const char *s, const char *needle)
{
    size_t ln = strlen(needle);
    if (!ln)
        return true;
    for (const char *p = s; *p; p++) {
        if (strncasecmp(p, needle, ln) == 0)
            return true;
    }
    return false;
}

static void copy_str(char *dst, size_t cap, const char *src)
{
    if (!cap)
        return;
    snprintf(dst, cap, "%s", src ? src : "");
}

static bool read_file_text(const char *path, char *buf, size_t cap)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return false;
    size_t n = fread(buf, 1, cap - 1, f);
    fclose(f);
    buf[n] = '\0';
    return n > 0;
}

static const char *find_json_value(const char *json, const char *key)
{
    char pat[80];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = json;
    while ((p = strstr(p, pat)) != NULL) {
        p += strlen(pat);
        while (*p && isspace((unsigned char)*p))
            p++;
        if (*p == ':') {
            p++;
            while (*p && isspace((unsigned char)*p))
                p++;
            return p;
        }
    }
    return NULL;
}

static bool json_get_int(const char *json, const char *key, int *out)
{
    const char *v = find_json_value(json, key);
    if (!v)
        return false;
    char *end = NULL;
    long n = strtol(v, &end, 10);
    if (end == v)
        return false;
    *out = (int)n;
    return true;
}

static bool json_get_float(const char *json, const char *key, float *out)
{
    const char *v = find_json_value(json, key);
    if (!v)
        return false;
    char *end = NULL;
    float f = strtof(v, &end);
    if (end == v)
        return false;
    *out = f;
    return true;
}

static bool json_get_string(const char *json, const char *key, char *out, size_t cap)
{
    const char *v = find_json_value(json, key);
    if (!v || *v != '"')
        return false;
    v++;
    size_t i = 0;
    while (*v && *v != '"' && i + 1 < cap) {
        if (*v == '\\' && v[1])
            v++;
        out[i++] = *v++;
    }
    out[i] = '\0';
    return i > 0;
}

static void parse_meta_json(const char *meta_path, wp_entry_t *e)
{
    char buf[4096];
    if (!read_file_text(meta_path, buf, sizeof(buf)))
        return;

    char tmp[96];
    if (json_get_string(buf, "title", tmp, sizeof(tmp)))
        copy_str(e->title, sizeof(e->title), tmp);
    if (json_get_string(buf, "orientation", tmp, sizeof(tmp)))
        e->landscape = (strcasecmp(tmp, "landscape") == 0);
    json_get_int(buf, "width", &e->width);
    json_get_int(buf, "height", &e->height);
    json_get_int(buf, "grid_nx", &e->grid_nx);
    json_get_int(buf, "grid_ny", &e->grid_ny);
    json_get_int(buf, "center_idx", &e->center_idx);
    json_get_float(buf, "max_tilt_deg", &e->max_tilt_deg);

    if (e->width > 0 && e->height > 0 && !json_get_string(buf, "orientation", tmp, sizeof(tmp)))
        e->landscape = e->width > e->height;
}

static bool pick_mp4_in_dir(const char *dir_path, char *out_mp4, size_t cap)
{
    DIR *d = opendir(dir_path);
    if (!d)
        return false;

    char fallback[WP_PATH_MAX] = "";
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (ent->d_name[0] == '.')
            continue;
        if (!has_suffix_ci(ent->d_name, ".mp4"))
            continue;
        if (contains_ci(ent->d_name, "preview"))
            continue;

        char cand[WP_PATH_MAX];
        if (snprintf(cand, sizeof(cand), "%s/%s", dir_path, ent->d_name) >= (int)sizeof(cand))
            continue;
        if (contains_ci(ent->d_name, "grid")) {
            copy_str(out_mp4, cap, cand);
            closedir(d);
            return true;
        }
        if (!fallback[0])
            copy_str(fallback, sizeof(fallback), cand);
    }
    closedir(d);

    if (fallback[0]) {
        copy_str(out_mp4, cap, fallback);
        return true;
    }
    return false;
}

static void init_entry_defaults(wp_entry_t *e, const char *name)
{
    memset(e, 0, sizeof(*e));
    copy_str(e->title, sizeof(e->title), name);
    e->grid_nx = 0;
    e->grid_ny = 0;
    e->center_idx = -1;
    e->max_tilt_deg = 25.0f;
}

static int cmp_entry(const void *a, const void *b)
{
    const wp_entry_t *ea = a;
    const wp_entry_t *eb = b;
    return strcasecmp(ea->title, eb->title);
}

int wp_library_scan(wp_library_t *lib)
{
    memset(lib, 0, sizeof(*lib));

    for (size_t r = 0; r < sizeof(SCAN_ROOTS) / sizeof(SCAN_ROOTS[0]); r++) {
        DIR *d = opendir(SCAN_ROOTS[r]);
        if (!d)
            continue;

        copy_str(lib->root_used, sizeof(lib->root_used), SCAN_ROOTS[r]);
        struct dirent *ent;
        while ((ent = readdir(d)) != NULL && lib->count < WP_MAX_ITEMS) {
            if (ent->d_name[0] == '.')
                continue;

            char full[WP_PATH_MAX];
            snprintf(full, sizeof(full), "%s/%s", SCAN_ROOTS[r], ent->d_name);
            struct stat st;
            if (stat(full, &st) != 0)
                continue;

            if (S_ISDIR(st.st_mode)) {
                char mp4[WP_PATH_MAX];
                if (!pick_mp4_in_dir(full, mp4, sizeof(mp4)))
                    continue;

                wp_entry_t *e = &lib->items[lib->count++];
                init_entry_defaults(e, ent->d_name);
                copy_str(e->dir_path, sizeof(e->dir_path), full);
                copy_str(e->mp4_path, sizeof(e->mp4_path), mp4);

                char meta[WP_PATH_MAX];
                if (snprintf(meta, sizeof(meta), "%s/meta.json", full) < (int)sizeof(meta))
                    parse_meta_json(meta, e);
            } else if (S_ISREG(st.st_mode) && has_suffix_ci(ent->d_name, ".mp4") &&
                       !contains_ci(ent->d_name, "preview")) {
                char stem[WP_NAME_MAX];
                copy_str(stem, sizeof(stem), ent->d_name);
                char *dot = strrchr(stem, '.');
                if (dot)
                    *dot = '\0';

                wp_entry_t *e = &lib->items[lib->count++];
                init_entry_defaults(e, stem);
                copy_str(e->dir_path, sizeof(e->dir_path), SCAN_ROOTS[r]);
                copy_str(e->mp4_path, sizeof(e->mp4_path), full);

                char meta[WP_PATH_MAX];
                snprintf(meta, sizeof(meta), "%s/%s.json", SCAN_ROOTS[r], stem);
                parse_meta_json(meta, e);
            }
        }
        closedir(d);
        if (lib->count > 0)
            break;
    }

    if (lib->count > 1)
        qsort(lib->items, (size_t)lib->count, sizeof(lib->items[0]), cmp_entry);

    return lib->count;
}
