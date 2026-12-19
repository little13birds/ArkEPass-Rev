#ifndef PASSPORT_SONIX_PCM_AIFF_H
#define PASSPORT_SONIX_PCM_AIFF_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

typedef struct {
    FILE *file;
    unsigned sample_rate;
    unsigned channels;
    unsigned bits_per_sample;
    bool little_endian;
    long data_start;
    uint64_t total_frames;
    uint64_t cur_frame;
} pcm_aiff_t;

bool pcm_aiff_open(pcm_aiff_t *a, FILE *file, unsigned *out_rate);
void pcm_aiff_close(pcm_aiff_t *a);
unsigned pcm_aiff_read_s32(pcm_aiff_t *a, int32_t *out_lr, unsigned want_frames);
bool pcm_aiff_seek_frame(pcm_aiff_t *a, uint64_t target_sample);
unsigned pcm_aiff_duration(const char *path, unsigned *out_rate, unsigned *out_bits, unsigned *out_kbps);

#endif
