#ifndef PASSPORT_SONIX_COVER_H
#define PASSPORT_SONIX_COVER_H

#include <lvgl.h>
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    lv_image_dsc_t dsc;
    uint16_t *pixels;
    lv_image_dsc_t blur_dsc;
    uint16_t *blur_pixels;
    bool valid;
} sonix_cover_t;

bool sonix_cover_load(const char *track_path, int target_px, sonix_cover_t *out);
void sonix_cover_free(sonix_cover_t *cover);

#endif
