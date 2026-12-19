#ifndef PASSPORT_MUSIC_LIBRARY_H
#define PASSPORT_MUSIC_LIBRARY_H

#include <stdbool.h>
#include <stddef.h>

typedef struct {
    char **tracks;
    size_t count;
    size_t selected;
} music_library_t;

bool music_library_open(music_library_t *library, const char *directory, const char *initial);
void music_library_close(music_library_t *library);
const char *music_basename(const char *path);

#endif
