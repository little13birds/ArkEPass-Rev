#pragma once

#include <stdbool.h>
#include "asset/wp_asset.h"

#include "asset/wp_session.h"
#define WP_MAX_ITEMS WP_LIMIT
#define WP_PATH_MAX 512
#define WP_NAME_MAX 96

typedef struct {
    char title[WP_NAME_MAX];
    char mp4_path[WP_PATH_MAX];
    char uuid[WP_UUID_LEN];
    wp_options_t defaults;
    bool video_only;
    bool has_audio;
    bool missing_audio;
    int rank;
    bool rotated_clockwise;
    bool landscape;
    int grid_nx;
    int grid_ny;
    int center_idx;
    unsigned time_frames, timeline_fps;
    float max_tilt_deg;
} wp_entry_t;

typedef struct {
    wp_entry_t items[WP_MAX_ITEMS];
    int count;
    int invalid_packages;
    int duplicate_packages;
    const wp_session_t *session;
} wp_library_t;

/* All native loop types, including ordinary videos. Callback borrows its inputs. */
typedef void (*wp_visit_fn)(void *, const wp_asset_t *, const char *, const char *);
int wp_packages_visit(wp_visit_fn visit, void *ctx);
/* Native packages follow the desktop order, legacy previews follow at the end. */
int wp_library_scan(wp_library_t *lib, const wp_session_t *session);
int wp_library_focus(const wp_library_t *lib, const char *id, const char *file);
int wp_next_preview(const wp_library_t *lib, int current, int direction);
