#define _POSIX_C_SOURCE 200809L
#include "wp_asset.h"
#include "cJSON.h"
#include <ctype.h>
#include <math.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

bool wp_valid_uuid(const char *s)
{
    if (!s || strlen(s) != 36) return false;
    for (int i = 0; i < 36; ++i) {
        bool dash = i == 8 || i == 13 || i == 18 || i == 23;
        if (dash ? s[i] != '-' : !isxdigit((unsigned char)s[i])) return false;
    }
    return true;
}

/* Support nested relative names, never leave the package via .. or a link. */
static bool media(char *out, const char *dir, const char *name)
{
    if (!name || !*name || *name == '/' || strpbrk(name, "\\:")) return false;
    size_t n = strlen(dir);
    if (!n || n >= WP_MEDIA_PATH) return false;
    memcpy(out, dir, n);
    if (out[n-1] == '/') --n;
    for (;;) {
        const char *slash = strchr(name, '/');
        size_t len = slash ? (size_t)(slash-name) : strlen(name);
        if (!len || (len == 1 && *name == '.') || (len == 2 && !strncmp(name,"..",2)) ||
            n + 1 + len >= WP_MEDIA_PATH) return false;
        out[n++] = '/';
        memcpy(out+n, name, len);
        n += len;
        out[n] = 0;
        struct stat st;
#ifdef _WIN32
        if (stat(out, &st)) return false;
#else
        if (lstat(out, &st)) return false;
#endif
        if (!slash) return S_ISREG(st.st_mode) && st.st_size > 0 && !access(out, R_OK);
        if (!S_ISDIR(st.st_mode)) return false;
        name = slash + 1;
    }
}

static bool integer(const cJSON *v, int lo, int hi)
{
    return cJSON_IsNumber(v) && v->valuedouble == v->valueint &&
           v->valueint >= lo && v->valueint <= hi;
}

unsigned wp_grid_sample_count(unsigned columns, unsigned rows, unsigned time_frames)
{
    if (!columns || !rows || columns > INT_MAX / rows) return 0;
    unsigned views = columns * rows;
    unsigned frames = time_frames ? time_frames : 1;
    return views <= INT_MAX / frames ? views * frames : 0;
}

unsigned wp_grid_sample_index(unsigned view, unsigned time_frames, unsigned fps, uint64_t elapsed_ms)
{
    if (!time_frames || !fps) return view;
    /* Keep the original clip clock independent of pose. The modular seconds
       calculation avoids overflow even for a long-running wallpaper. */
    uint64_t seconds = (elapsed_ms / 1000) % time_frames;
    uint64_t frame = (seconds * fps + (elapsed_ms % 1000) * fps / 1000) % time_frames;
    return view * time_frames + (unsigned)frame;
}

const char *wp_parse_package(const cJSON *root, const char *dir, wp_asset_t *out)
{
    *out = (wp_asset_t){.defaults = {1, 1, 0}};
    if (!integer(cJSON_GetObjectItem(root, "version"), 1, 2)) return "version";
    const char *uuid = cJSON_GetStringValue(cJSON_GetObjectItem(root, "uuid"));
    if (!wp_valid_uuid(uuid)) return "uuid";
    for (int i = 0; i < 36; ++i) out->uuid[i] = (char)tolower((unsigned char)uuid[i]);
    const cJSON *loop = cJSON_GetObjectItem(root, "loop");
    if (!cJSON_IsObject(loop) ||
        !media(out->video, dir, cJSON_GetStringValue(cJSON_GetObjectItem(loop,"file"))))
        return "loop.file";
    const cJSON *intro = cJSON_GetObjectItem(root,"intro");
    if (cJSON_IsTrue(cJSON_GetObjectItem(intro,"enabled"))) {
        char path[WP_MEDIA_PATH];
        if (!integer(cJSON_GetObjectItem(intro,"duration"),1,2147483647) ||
            !media(path,dir,cJSON_GetStringValue(cJSON_GetObjectItem(intro,"file"))))
            return "intro";
    }
    const cJSON *audio = cJSON_GetObjectItemCaseSensitive(loop, "audio");
    out->embedded = cJSON_IsTrue(audio);
    const char *file = cJSON_GetStringValue(cJSON_GetObjectItem(audio,"file"));
    const char *ext = file ? strrchr(file,'.') : NULL;
    if (cJSON_IsObject(audio) && (!ext || (strcasecmp(ext,".m4a") && strcasecmp(ext,".mp4")) ||
        !media(out->audio,dir,file))) {
        out->audio[0] = 0;
        out->missing_audio = true;
    }
    const cJSON *g = cJSON_GetObjectItemCaseSensitive(loop, "view_grid");
    if (!g || cJSON_IsNull(g)) return NULL;
    if (!cJSON_IsObject(g)) return "loop.view_grid";
    if (out->embedded) {
        /* Grid sample order is determined by pose, not a playback timeline. */
        out->missing_audio = true;
        out->embedded = false;
    }
    const cJSON *cols = cJSON_GetObjectItemCaseSensitive(g,"columns");
    const cJSON *rows = cJSON_GetObjectItemCaseSensitive(g,"rows");
    const cJSON *center = cJSON_GetObjectItemCaseSensitive(g,"center");
    const cJSON *tilt = cJSON_GetObjectItemCaseSensitive(g,"tilt_deg");
    const cJSON *speed = cJSON_GetObjectItemCaseSensitive(g,"recenter");
    const cJSON *sens = cJSON_GetObjectItemCaseSensitive(g,"sensitivity");
    if (!integer(cols,2,INT_MAX) || !integer(rows,2,INT_MAX) ||
        cols->valueint > INT_MAX / rows->valueint ||
        (center && !integer(center,0,cols->valueint*rows->valueint-1)))
        return "loop.view_grid dimensions/center";
    out->grid = (wp_grid_t){
        .columns = cols->valueint, .rows = rows->valueint,
        .center = center ? center->valueint : rows->valueint/2*cols->valueint + cols->valueint/2,
        .tilt_deg = cJSON_IsNumber(tilt) && tilt->valuedouble >= 3 && tilt->valuedouble <= 75
                    ? (float)tilt->valuedouble : 20.0f,
        .rotated_clockwise = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(g,"rotated_clockwise"))
    };
    const cJSON *time_frames = cJSON_GetObjectItemCaseSensitive(g,"time_frames");
    const cJSON *timeline_fps = cJSON_GetObjectItemCaseSensitive(g,"timeline_fps");
    if (time_frames || timeline_fps) {
        const char *packing = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(g,"packing"));
        if (!integer(time_frames,2,INT_MAX) || !integer(timeline_fps,1,INT_MAX) ||
            !packing || strcmp(packing,"view_major") ||
            !wp_grid_sample_count(out->grid.columns,out->grid.rows,time_frames->valueint))
            return "loop.view_grid timeline";
        out->grid.time_frames = time_frames->valueint;
        out->grid.timeline_fps = timeline_fps->valueint;
    }
    if (integer(speed,0,5)) out->defaults.recenter = speed->valueint;
    if (integer(sens,0,2)) out->defaults.sensitivity = sens->valueint;
    return NULL;
}

bool wp_pref_path(char *out, size_t cap, const char *uuid, const char *video)
{
    int n;
    if (*uuid) {
        if (!wp_valid_uuid(uuid)) return false;
        n = snprintf(out, cap, WP_SD "/.passport-wp-%s", uuid);
    } else {
        uint32_t h = 2166136261u;
        while (*video) h = (h ^ (unsigned char)*video++) * 16777619u;
        n = snprintf(out, cap, WP_SD "/.passport-wp-%08x", (unsigned)h);
    }
    return n > 0 && (size_t)n < cap;
}

static bool valid(wp_options_t p)
{
    return p.recenter < WP_RECENTER_COUNT && p.sensitivity <= 2 &&
           p.preview_angle <= 270 && p.preview_angle % 90 == 0;
}

int wp_options_encode(char *out, size_t cap, const char *uuid, const char *video,
                      wp_options_t d, wp_options_t p)
{
    if (!valid(p)) return -1;
    if (!*uuid)
        return snprintf(out, cap, "V1 %u %u %u\n%s", p.recenter,p.preview_angle,p.sensitivity,video);
    if (!wp_valid_uuid(uuid)) return -1;
    unsigned mask = (p.recenter != d.recenter) | ((p.sensitivity != d.sensitivity) << 1)
                    | ((p.preview_angle != d.preview_angle) << 2);
    return snprintf(out, cap, "V2 %u %u %u %u\n%s",mask,p.recenter,p.preview_angle,p.sensitivity,uuid);
}

wp_options_t wp_options_load(const char *uuid, const char *video, wp_options_t d)
{
    char path[128], key[520], line[80];
    if (!wp_pref_path(path,sizeof path,uuid,video)) return d;
    FILE *f = fopen(path,"rb");
    if (!f) return d;
    unsigned mask = 7;
    wp_options_t p;
    char extra;
    bool ok = fgets(line,sizeof line,f) && fgets(key,sizeof key,f) &&
              !strcmp(key,*uuid ? uuid : video) && fgetc(f) == EOF && !ferror(f);
    fclose(f);
    if (!ok) return d;
    if (*uuid) {
        if (sscanf(line,"V2 %1u %1u %3u %1u %c",&mask,&p.recenter,&p.preview_angle,
                   &p.sensitivity,&extra) != 4 || mask > 7) return d;
    } else if (sscanf(line,"V1 %1u %3u %1u %c",&p.recenter,&p.preview_angle,
                      &p.sensitivity,&extra) != 3) return d;
    if (!valid(p)) return d;
    if (mask & 1) d.recenter = p.recenter;
    if (mask & 2) d.sensitivity = p.sensitivity;
    if (mask & 4) d.preview_angle = p.preview_angle;
    return d;
}

float wp_recenter_speed(unsigned level)
{
    static const float speeds[WP_RECENTER_COUNT] = {0,0.25f,0.45f,0.75f,1.2f,2.0f};
    return speeds[level < WP_RECENTER_COUNT ? level : 1];
}

void wp_project(float ex, float ey, float tilt, unsigned angle, unsigned sensitivity,
                float *x, float *y)
{
    float span = fmaxf(0.05f, sinf(tilt * 0.0174532925f));
    span *= sensitivity == 0 ? 1.5f : sensitivity == 2 ? 0.65f : 1.0f;
    switch (angle % 360) {
    case 90:  *x = -ey; *y = -ex; break;
    case 180: *x = -ex; *y = ey; break;
    case 270: *x = ey; *y = ex; break;
    default:  *x = ex; *y = -ey; break;
    }
    *x = fminf(1, fmaxf(-1, *x / span));
    *y = fminf(1, fmaxf(-1, *y / span));
}
