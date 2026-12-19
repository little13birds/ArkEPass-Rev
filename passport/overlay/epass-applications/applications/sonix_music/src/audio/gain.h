#ifndef PASSPORT_MUSIC_GAIN_H
#define PASSPORT_MUSIC_GAIN_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    int32_t current, target, step;
    unsigned remaining;
} music_gain_t;

int32_t music_volume_gain(unsigned percent);
int32_t music_volume_gain_rg(unsigned percent, float rg_gain_db, float rg_peak);
void music_gain_target(music_gain_t *gain, int32_t target, unsigned frames);
void music_gain_apply(music_gain_t *gain, const int32_t *stereo, void *output,
                      size_t frames, unsigned bits);

#endif
