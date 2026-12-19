#ifndef PASSPORT_SONIX_OGG_TREMOR_H
#define PASSPORT_SONIX_OGG_TREMOR_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "ivorbisfile.h"

typedef struct {
    OggVorbis_File vf;
    FILE *file;
    unsigned sample_rate;
    unsigned channels;
    bool open;
} ogg_tremor_t;

bool ogg_tremor_open(ogg_tremor_t *o, FILE *file, unsigned *out_rate);
void ogg_tremor_close(ogg_tremor_t *o);
unsigned ogg_tremor_read_s32(ogg_tremor_t *o, int32_t *out_lr, unsigned want_frames);
bool ogg_tremor_seek_frame(ogg_tremor_t *o, uint64_t target_sample);

#endif
