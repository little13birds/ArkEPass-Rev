#pragma once

#include <stdbool.h>

#define WP_MAX_ITEMS 64
#define WP_PATH_MAX 512
#define WP_NAME_MAX 96

typedef struct {
    char title[WP_NAME_MAX];
    char mp4_path[WP_PATH_MAX];
    char dir_path[WP_PATH_MAX];
    bool landscape;
    int width;
    int height;
    int grid_nx;
    int grid_ny;
    int center_idx;
    float max_tilt_deg;
} wp_entry_t;

typedef struct {
    wp_entry_t items[WP_MAX_ITEMS];
    int count;
    char root_used[WP_PATH_MAX];
} wp_library_t;

/* Scan /sd/wallpaper (plus fallback paths) for 3D wallpaper bundles or .mp4 files. */
int wp_library_scan(wp_library_t *lib);
