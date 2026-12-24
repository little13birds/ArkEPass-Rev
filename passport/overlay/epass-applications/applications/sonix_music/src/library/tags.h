#ifndef PASSPORT_SONIX_TAGS_H
#define PASSPORT_SONIX_TAGS_H

#include <stdbool.h>

typedef struct {
    char title[96];
    char artist[96];
    char album[96];
    char album_artist[96];
    char genre[48];
    int year;
    int track_number;
    int disc_number;
    float rg_gain_db;
    float rg_peak;
    bool has_rg;
    bool has_tags;
    bool cue_whole; /* derived by scanner, not persisted as media metadata */
} sonix_tags_t;

void sonix_tags_read(const char *path, sonix_tags_t *out);
char *sonix_tags_read_lyrics(const char *path);
const char *sonix_tags_display_artist(const sonix_tags_t *tags);

#endif
