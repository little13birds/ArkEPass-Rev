#ifndef PASSPORT_SONIX_MP3_MAD_H
#define PASSPORT_SONIX_MP3_MAD_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "mad.h"

enum {
    MAD_IN_BUF_BYTES = 16384,
    MAD_MAX_FRAME_SAMPLES = 1152,
};

typedef struct {
    FILE *file;
    long file_size;
    long audio_start;
    unsigned sample_rate;
    unsigned channels;
    unsigned frame_samples;
    unsigned total_frames;
    bool has_toc;
    uint8_t toc[100];

    struct mad_stream stream;
    struct mad_frame frame;
    struct mad_synth synth;
    bool mad_init;
    bool eof;

    uint8_t in_buf[MAD_IN_BUF_BYTES + MAD_BUFFER_GUARD];
    size_t in_len;

    int32_t pcm_buf[MAD_MAX_FRAME_SAMPLES * 2];
    unsigned pcm_off;
    unsigned pcm_len;
} mp3_mad_t;

bool mp3_mad_open(mp3_mad_t *m, FILE *file, unsigned *out_rate);
void mp3_mad_close(mp3_mad_t *m);
unsigned mp3_mad_read_s32(mp3_mad_t *m, int32_t *out_lr, unsigned want_frames);
bool mp3_mad_seek_frame(mp3_mad_t *m, uint64_t target_sample);

#endif
