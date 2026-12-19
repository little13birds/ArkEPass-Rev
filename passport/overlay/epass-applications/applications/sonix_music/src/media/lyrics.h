#ifndef SONIX_MUSIC_LYRICS_H
#define SONIX_MUSIC_LYRICS_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    int32_t ms;
    const char *text;
} lyrics_line_t;

typedef struct {
    lyrics_line_t *lines;
    int count;
    bool synced;
    char *arena;
} lyrics_t;

/*
 * Load lyrics for `path` from `<dir>/<basename>.lrc`, `<dir>/<title>.lrc`,
 * `<dir>/<basename>.txt`, or `<dir>/<title>.txt`.
 * Returns true if at least one line was parsed; caller must free with lyrics_free().
 */
bool lyrics_load(const char *path, const char *title, lyrics_t *out);

void lyrics_free(lyrics_t *lyrics);

/*
 * Return the active line index at `ms` for synced lyrics, or -1 if before the
 * first timestamp or if lyrics are untimed/empty.
 */
int lyrics_line_at(const lyrics_t *lyrics, int32_t ms);

#endif
