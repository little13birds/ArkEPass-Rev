#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define EPASS_CUE_MAX 99
#define EPASS_CUE_NAME 512
#define EPASS_CUE_TEXT 256

typedef struct {
    unsigned number;
    uint32_t frame;
    char title[EPASS_CUE_TEXT], performer[EPASS_CUE_TEXT];
    char file[EPASS_CUE_NAME];
} epass_cue_track_t;

typedef struct {
    char title[EPASS_CUE_TEXT], performer[EPASS_CUE_TEXT];
    epass_cue_track_t tracks[EPASS_CUE_MAX];
    size_t count;
} epass_cue_t;

bool epass_cue_read(const char *path, epass_cue_t *cue);
uint32_t epass_cue_ms(uint32_t frame);

/* Stable virtual ID: absolute cue-file path, slash, two-digit TRACK number.
 * The CUE remains a regular file on disk. Never send the virtual ID to a decoder. */
typedef struct {
    char cue[1024], audio[1024];
    unsigned number;
    uint32_t start_frame, end_frame; /* end_frame == 0 means physical EOF */
    char title[EPASS_CUE_TEXT], performer[EPASS_CUE_TEXT];
    char album[EPASS_CUE_TEXT], album_artist[EPASS_CUE_TEXT];
} epass_cue_ref_t;
bool epass_cue_ref_id(const char *path, char *cue, size_t cap, unsigned *number);
bool epass_cue_ref_resolve(const char *path, epass_cue_ref_t *ref);
bool epass_cue_ref_media(const char *path, char *out,size_t cap);

bool epass_cue_find_for_audio(const char *path,char *out,size_t cap);

/* Recorder marks use the same CUE parser and atomic file replacement.
 * Start at zero is implicit; the returned array contains user marks only. */
unsigned epass_cue_recording_load(const char *audio,uint32_t duration_ms,unsigned *out,unsigned cap);
bool epass_cue_recording_save(const char *audio,const unsigned *ms,unsigned count);
void epass_cue_recording_discard(const char *audio);
