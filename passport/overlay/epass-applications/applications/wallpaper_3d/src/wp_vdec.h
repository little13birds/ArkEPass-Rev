#pragma once

#include "hal_display.h"
#include <stdbool.h>

typedef struct wp_vdec wp_vdec_t;

int wp_vdec_init(wp_vdec_t **out_v, hal_display_t *drm,
                 int screen_w, int screen_h);
void wp_vdec_destroy(wp_vdec_t *v);

/* initial_angle < 0 selects 90 when display_w > display_h, else 0. */
int wp_vdec_open(wp_vdec_t *v, const char *mp4_path, int initial_angle, unsigned expected_frames);
void wp_vdec_close(wp_vdec_t *v);

/* Decode and flip an IDR grid frame synchronously onto HAL_DISPLAY_LAYER_VIDEO. */
int wp_vdec_show_frame(wp_vdec_t *v, unsigned int sample_idx);

/* Change rotation (0, 90, 180, 270) and re-display current frame. */
int wp_vdec_set_rotation(wp_vdec_t *v, int angle);

unsigned int wp_vdec_frame_count(const wp_vdec_t *v);
int wp_vdec_width(const wp_vdec_t *v);
int wp_vdec_height(const wp_vdec_t *v);
int wp_vdec_angle(const wp_vdec_t *v);
unsigned int wp_vdec_current_idx(const wp_vdec_t *v);
