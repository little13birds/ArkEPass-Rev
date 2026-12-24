#define _POSIX_C_SOURCE 200809L
#include "wp_library.h"

#include "cJSON.h"
#include <dirent.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

static const char *const SCAN_ROOTS[] = {
    WP_SD "/wallpaper",
    WP_SD "/wallpapers",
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

static bool file_type(const char *path, bool dir)
{
    struct stat st;
#ifdef _WIN32
    if (stat(path,&st)) return false;
#else
    if (lstat(path,&st)) return false;
#endif
    return dir ? S_ISDIR(st.st_mode) : S_ISREG(st.st_mode);
}

static cJSON *read_json(const char *path)
{
    if (!file_type(path,false)) return NULL;
    FILE *f = fopen(path,"rb");
    if (!f) return NULL;
    cJSON *root = NULL;
    if (!fseek(f,0,SEEK_END)) {
        long n = ftell(f);
        if (n > 0 && n <= 1024*1024 && !fseek(f,0,SEEK_SET)) {
            char *buf = malloc((size_t)n+1);
            if (buf && fread(buf,1,n,f) == (size_t)n) {
                buf[n] = 0;
                root = cJSON_Parse(buf);
            }
            free(buf);
        }
    }
    fclose(f);
    return root;
}

static int number(const cJSON *root, const char *key, int fallback)
{
    const cJSON *n = cJSON_GetObjectItem(root,key);
    return cJSON_IsNumber(n) && n->valuedouble == n->valueint ? n->valueint : fallback;
}

static void parse_meta_json(const char *path, wp_entry_t *e)
{
    cJSON *root = read_json(path);
    if (!root) return;
    const char *name = cJSON_GetStringValue(cJSON_GetObjectItem(root,"title"));
    const char *orient = cJSON_GetStringValue(cJSON_GetObjectItem(root,"orientation"));
    if (name && *name) copy_str(e->title,sizeof e->title,name);
    int width = number(root,"width",0), height = number(root,"height",0);
    e->landscape = orient ? !strcasecmp(orient,"landscape") : height > 0 && width > height;
    int nx = number(root,"grid_nx",0), ny = number(root,"grid_ny",0);
    if (nx > 0 && ny > 0 && nx <= INT_MAX / ny) {
        e->grid_nx = nx;
        e->grid_ny = ny;
    }
    e->center_idx = number(root,"center_idx",-1);
    const cJSON *tilt = cJSON_GetObjectItem(root,"max_tilt_deg");
    if (cJSON_IsNumber(tilt) && tilt->valuedouble > 1 && tilt->valuedouble <= 90)
        e->max_tilt_deg = (float)tilt->valuedouble;
    cJSON_Delete(root);
}

static int visit_packages(wp_visit_fn visit, void *ctx, int *invalid_out, int *dup_out)
{
    const char *roots[] = {WP_NAND, WP_SD "/assets"};
    char (*seen)[WP_UUID_LEN] = calloc(WP_MAX_ITEMS,WP_UUID_LEN);
    if (!seen) return -1;
    int count = 0, invalid = 0, dups = 0;
    for (size_t i = 0; i < sizeof roots/sizeof *roots; ++i) {
        DIR *d = opendir(roots[i]);
        if (!d) continue;
        struct dirent *ent;
        while (count < WP_MAX_ITEMS && (ent = readdir(d))) {
            char dir[WP_MEDIA_PATH];
            if (ent->d_name[0] == '.' ||
                snprintf(dir,sizeof dir,"%s/%s",roots[i],ent->d_name) >= (int)sizeof dir ||
                !file_type(dir,true)) continue;
            char path[WP_MEDIA_PATH + 16];
            snprintf(path,sizeof path,"%s/epconfig.json",dir);
            if (!file_type(path,false)) continue;
            cJSON *root = read_json(path);
            if (!root) {
                ++invalid;
                fprintf(stderr,"wallpaper: %s: unreadable epconfig.json\n",dir);
                continue;
            }
            wp_asset_t asset;
            const char *err = wp_parse_package(root,dir,&asset);
            if (!err) {
                int j = 0;
                while (j < count && strcmp(seen[j],asset.uuid)) ++j;
                if (j == count) {
                    strcpy(seen[count++],asset.uuid);
                    const char *name = cJSON_GetStringValue(cJSON_GetObjectItem(root,"name"));
                    visit(ctx,&asset,dir,name && *name ? name : ent->d_name);
                } else {
                    ++dups;
                    fprintf(stderr,"wallpaper: %s: duplicate uuid %s\n",dir,asset.uuid);
                }
            } else {
                ++invalid;
                fprintf(stderr,"wallpaper: %s: invalid %s\n",dir,err);
            }
            cJSON_Delete(root);
        }
        closedir(d);
    }
    free(seen);
    if (invalid_out) *invalid_out = invalid;
    if (dup_out) *dup_out = dups;
    return count;
}

int wp_packages_visit(wp_visit_fn visit, void *ctx)
{
    return visit_packages(visit, ctx, NULL, NULL);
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
        if (!file_type(cand,false)) continue;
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
    e->rank = WP_LIMIT + 1;
    e->grid_nx = 0;
    e->grid_ny = 0;
    e->center_idx = -1;
    e->max_tilt_deg = 25.0f;
}

static int cmp_entry(const void *a, const void *b)
{
    const wp_entry_t *ea = a;
    const wp_entry_t *eb = b;
    if (ea->rank != eb->rank) return ea->rank - eb->rank;
    int diff = strcasecmp(ea->title, eb->title);
    return diff ? diff : strcmp(ea->mp4_path, eb->mp4_path);
}

static void add_package(void *ctx, const wp_asset_t *asset, const char *dir, const char *name)
{
    wp_library_t *lib = ctx;
    if (lib->count >= WP_MAX_ITEMS) return;
    wp_entry_t *e = &lib->items[lib->count++];
    init_entry_defaults(e,name);
    strcpy(e->uuid,asset->uuid);
    int pos = wp_session_rank(lib->session,e->uuid);
    e->rank = pos >= 0 ? pos : WP_LIMIT;
    e->video_only = asset->grid.columns == 0;
    e->has_audio = asset->embedded || asset->audio[0] != '\0';
    e->missing_audio = asset->missing_audio;
    strcpy(e->mp4_path,asset->video);
    (void)dir;
    e->grid_nx = asset->grid.columns;
    e->grid_ny = asset->grid.rows;
    e->center_idx = asset->grid.center;
    e->time_frames = asset->grid.time_frames;
    e->timeline_fps = asset->grid.timeline_fps;
    e->max_tilt_deg = asset->grid.tilt_deg;
    e->rotated_clockwise = asset->grid.rotated_clockwise;
    e->defaults = asset->defaults;
}

int wp_library_scan(wp_library_t *lib, const wp_session_t *session)
{
    memset(lib, 0, sizeof(*lib));

    lib->session = session;
    visit_packages(add_package, lib, &lib->invalid_packages, &lib->duplicate_packages);
    int packages = lib->count;
    for (size_t r = 0; r < sizeof(SCAN_ROOTS) / sizeof(SCAN_ROOTS[0]); r++) {
        DIR *d = opendir(SCAN_ROOTS[r]);
        if (!d)
            continue;

        struct dirent *ent;
        while ((ent = readdir(d)) != NULL && lib->count < WP_MAX_ITEMS) {
            if (ent->d_name[0] == '.')
                continue;

            char full[WP_PATH_MAX];
            if (snprintf(full, sizeof(full), "%s/%s", SCAN_ROOTS[r], ent->d_name) >= (int)sizeof(full)) continue;
            if (file_type(full,true)) {
                char mp4[WP_PATH_MAX];
                if (!pick_mp4_in_dir(full, mp4, sizeof(mp4)))
                    continue;

                wp_entry_t *e = &lib->items[lib->count++];
                init_entry_defaults(e, ent->d_name);
                copy_str(e->mp4_path, sizeof(e->mp4_path), mp4);

                char meta[WP_PATH_MAX];
                if (snprintf(meta, sizeof(meta), "%s/meta.json", full) < (int)sizeof(meta))
                    parse_meta_json(meta, e);
            } else if (has_suffix_ci(ent->d_name, ".mp4") && file_type(full,false) &&
                       !contains_ci(ent->d_name, "preview")) {
                char stem[WP_PATH_MAX];
                copy_str(stem, sizeof(stem), ent->d_name);
                char *dot = strrchr(stem, '.');
                if (dot)
                    *dot = '\0';

                wp_entry_t *e = &lib->items[lib->count++];
                init_entry_defaults(e, stem);
                copy_str(e->mp4_path, sizeof(e->mp4_path), full);

                char meta[WP_PATH_MAX];
                if (snprintf(meta, sizeof(meta), "%s/%s.json", SCAN_ROOTS[r], stem) < (int)sizeof meta)
                    parse_meta_json(meta, e);
            }
        }
        closedir(d);
        if (lib->count > packages)
            break;
    }

    if (lib->count > 1)
        qsort(lib->items, (size_t)lib->count, sizeof(lib->items[0]), cmp_entry);

    return lib->count;
}

int wp_library_focus(const wp_library_t *lib, const char *id, const char *file)
{
    int current = 0;
    for (int i=0; i<lib->count; ++i) {
        const wp_entry_t *e = &lib->items[i];
        if (*id ? !strcmp(id,e->uuid) : (*file && !strcmp(file,e->mp4_path))) return i;
        if (*e->uuid && !strcmp(e->uuid,lib->session->current)) current = i;
    }
    return current;
}

int wp_next_preview(const wp_library_t *lib, int current, int direction)
{
    int i = current;
    for (int n=1; n<lib->count; ++n) {
        i = (i + direction + lib->count) % lib->count;
        if (!lib->items[i].video_only) return i;
    }
    return current;
}
