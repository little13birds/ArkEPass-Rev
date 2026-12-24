#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifndef WP_SD
#define WP_SD "/sd"
#endif
#ifndef WP_NAND
#define WP_NAND "/assets"
#endif
#define WP_MEDIA_PATH 128
#define WP_UUID_LEN 37
#define WP_RECENTER_COUNT 6
typedef struct {
    unsigned recenter, sensitivity;
    unsigned preview_angle; /* Frame rotation for the standalone viewer only. */
} wp_options_t;

typedef struct {
    unsigned columns, rows, center;
    unsigned time_frames, timeline_fps; /* zero for a static grid */
    float tilt_deg;
    bool rotated_clockwise; /* Axes in a pre-rendered portrait video. */
} wp_grid_t;

typedef struct {
    char uuid[WP_UUID_LEN], video[WP_MEDIA_PATH], audio[WP_MEDIA_PATH];
    bool embedded, missing_audio;
    wp_grid_t grid;
    wp_options_t defaults;
} wp_asset_t;

struct cJSON;
/* The desktop already owns the JSON tree. No second read or retained pointers. */
const char *wp_parse_package(const struct cJSON *root, const char *dir, wp_asset_t *out);
bool wp_valid_uuid(const char *s);
unsigned wp_grid_sample_count(unsigned columns, unsigned rows, unsigned time_frames);
unsigned wp_grid_sample_index(unsigned view, unsigned time_frames, unsigned fps, uint64_t elapsed_ms);
bool wp_pref_path(char *out, size_t cap, const char *uuid, const char *video);
wp_options_t wp_options_load(const char *uuid, const char *video, wp_options_t defaults);
int wp_options_encode(char *out, size_t cap, const char *uuid, const char *video,
                      wp_options_t defaults, wp_options_t current);
float wp_recenter_speed(unsigned level);
void wp_project(float ex, float ey, float tilt, unsigned angle, unsigned sensitivity,
                float *x, float *y);
