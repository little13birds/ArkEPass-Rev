#ifndef PASSPORT_SONIX_AAC_M4A_H
#define PASSPORT_SONIX_AAC_M4A_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include <neaacdec.h>

enum { AAC_MAX_FRAME_SAMPLES = 2048 };

typedef struct {
    uint64_t offset;
    uint32_t size;
} m4a_sample_t;

typedef struct {
    FILE *file;
    long file_size;
    bool is_m4a;
    unsigned sample_rate;
    unsigned channels;
    uint64_t total_samples;
    uint64_t media_start_sample; /* MP4 edit list offset in decoded samples */

    NeAACDecHandle dec;
    bool dec_open;

    /* M4A sample table */
    m4a_sample_t *samples;
    uint32_t sample_count;
    uint32_t sample_idx;

    /* ADTS streaming buffer */
    uint8_t adts_buf[16384];
    size_t adts_len;
    size_t adts_pos;
    long adts_start;
    bool eof;

    int32_t pcm_buf[AAC_MAX_FRAME_SAMPLES * 2];
    unsigned pcm_off;
    unsigned pcm_len;
} aac_m4a_t;

bool aac_m4a_open(aac_m4a_t *a, FILE *file, bool is_m4a, unsigned *out_rate);
void aac_m4a_close(aac_m4a_t *a);
unsigned aac_m4a_read_s32(aac_m4a_t *a, int32_t *out_lr, unsigned want_frames);
bool aac_m4a_seek_frame(aac_m4a_t *a, uint64_t target_sample);
unsigned aac_m4a_duration(const char *path, bool is_m4a, unsigned *out_rate, unsigned *out_kbps);

#endif
