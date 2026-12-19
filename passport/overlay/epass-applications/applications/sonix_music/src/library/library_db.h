#pragma once

#include "tags.h"
#include <stdbool.h>

typedef struct music_db music_db_t;

bool music_db_exists_populated(const char *path);
music_db_t *music_db_open(const char *path, bool *rebuilt);
bool music_db_begin(music_db_t *db);
bool music_db_track(music_db_t *db, const char *path, sonix_tags_t *tags);
bool music_db_track_ex(music_db_t *db, const char *path, sonix_tags_t *tags, bool force_refresh);
bool music_db_search_get(music_db_t *db, const char *path, const char *dict_sig,
                         char *keys_out[5]);
bool music_db_search_put(music_db_t *db, const char *path, const char *dict_sig,
                         char *const keys[5]);
bool music_db_finish(music_db_t *db, unsigned *removed);
void music_db_close(music_db_t *db);
void music_db_purge(const char *path);
const char *music_db_error(void);
