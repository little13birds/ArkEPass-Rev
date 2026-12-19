#ifndef PASSPORT_SONIX_OGG_OPUS_H
#define PASSPORT_SONIX_OGG_OPUS_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include <ogg/ogg.h>
#include <opus.h>

enum { OPUS_MAX_FRAME_SAMPLES = 5760 };

typedef struct {
    FILE *file;
    long file_size;
    long data_start;
    unsigned channels;
    unsigned pre_skip;
    uint64_t total_samples;

    ogg_sync_state oy;
    ogg_stream_state os;
    bool stream_init;
    bool sync_init;
    bool eof;
    int serial;

    OpusDecoder *dec;
    uint32_t skip_left;
    int32_t pcm_buf[OPUS_MAX_FRAME_SAMPLES * 2];
    unsigned pcm_off;
    unsigned pcm_len;
} ogg_opus_t;

bool ogg_opus_open(ogg_opus_t *o, FILE *file, unsigned *out_rate);
void ogg_opus_close(ogg_opus_t *o);
unsigned ogg_opus_read_s32(ogg_opus_t *o, int32_t *out_lr, unsigned want_frames);
bool ogg_opus_seek_frame(ogg_opus_t *o, uint64_t target_sample);
unsigned ogg_opus_duration(const char *path, unsigned *out_kbps);

#endif
