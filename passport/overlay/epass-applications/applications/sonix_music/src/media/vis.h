#ifndef PASSPORT_SONIX_VIS_H
#define PASSPORT_SONIX_VIS_H

#include <lvgl.h>
#include <stdbool.h>
#include <stdint.h>

typedef enum {
    VIS_MODE_OFF = 0,
    VIS_MODE_SPECTRUM,
    VIS_MODE_WAVEFORM,
    VIS_MODE_POLAR_LEVEL,
    VIS_MODE_POLAR_SAMPLE,
    VIS_MODE_LISSAJOUS,
    VIS_MODE_COUNT
} sonix_vis_mode_t;

enum {
    VIS_SPEC_PTS = 160,
    VIS_FFT_N = 512,
    VIS_POLAR_BINS = 73,
};

typedef struct {
    lv_image_dsc_t dsc;
    uint16_t *pixels;
    uint16_t *bg_pixels;
    uint8_t *vec_glow;
    bool has_bg;
    int px;
    int16_t spec_hist[VIS_FFT_N];
    int spec_fast[VIS_SPEC_PTS];
    int spec_slow[VIS_SPEC_PTS];
    unsigned cached_rate;
    uint16_t spec_b0[VIS_SPEC_PTS];
    uint16_t spec_b1[VIS_SPEC_PTS];
    uint8_t spec_frac_q8[VIS_SPEC_PTS];
    int16_t spec_tilt_q8[VIS_SPEC_PTS];
    int polar_fast[VIS_POLAR_BINS];
    int polar_peak[VIS_POLAR_BINS];
    int16_t vec_batch[256 * 2];
    unsigned vec_batch_len;
    int corr_smooth;
    unsigned hud_fps;
    bool hud_has_fps;
    int hud_sync_ms;
} sonix_vis_t;

bool sonix_vis_init(sonix_vis_t *vis, int px);
void sonix_vis_free(sonix_vis_t *vis);
void sonix_vis_reset(sonix_vis_t *vis);
void sonix_vis_set_bg(sonix_vis_t *vis, const uint16_t *cover_pixels, bool enable);
void sonix_vis_set_hud(sonix_vis_t *vis, unsigned fps, bool has_fps, int sync_ms);
void sonix_vis_render(sonix_vis_t *vis, sonix_vis_mode_t mode,
                      const int16_t *lr, unsigned frames, unsigned rate);
const char *sonix_vis_mode_name(sonix_vis_mode_t mode);

#endif
