#ifndef PASSPORT_MUSIC_LIBRARY_H
#define PASSPORT_MUSIC_LIBRARY_H

#include "tags.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <sys/types.h>

typedef enum {
    LIB_STAGE_IDLE = 0,
    LIB_STAGE_SCAN_DIR,
    LIB_STAGE_INDEX_TAGS,
    LIB_STAGE_COMMIT_DB,
    LIB_STAGE_DONE,
} lib_scan_stage_t;

typedef struct {
    char **tracks;
    sonix_tags_t *tags;
    char **search_keys;
    char *root;
    size_t count;
    size_t selected;
    bool truncated;

    pthread_mutex_t mu;
    bool mu_ready;
    pthread_t worker;
    bool worker_active;
    bool force_rescan;
    atomic_bool abort_scan;
    atomic_bool scanning;
    atomic_bool indexing;
    atomic_int scan_stage;
    atomic_uint scan_total;
    atomic_uint scan_done;
    atomic_uint scan_seq;
    char scan_msg[160];
    atomic_uint version;
    atomic_uint db_removed;
    atomic_bool db_rebuilt;
    atomic_bool db_failed;
    char db_error[160];
} music_library_t;

typedef struct {
    char *name;
    bool is_dir;
    bool cue_group;
    size_t track_index;
    bool whole_cue;
} music_browser_entry_t;

typedef struct {
    music_browser_entry_t *entries;
    size_t count;
} music_browser_t;

typedef enum {
    MUSIC_GROUP_ALBUM = 0,
    MUSIC_GROUP_ARTIST,
    MUSIC_GROUP_ALBUM_ARTIST,
    MUSIC_GROUP_GENRE,
    MUSIC_GROUP_YEAR,
    MUSIC_GROUP_PLAYLIST,
} music_group_kind_t;

typedef struct {
    char *name;
    size_t track_count;
} music_group_entry_t;

typedef struct {
    music_group_entry_t *entries;
    size_t count;
} music_group_list_t;

typedef struct {
    size_t *indices;
    size_t count;
} music_index_list_t;

typedef enum {
    MUSIC_SEARCH_ALL = 0,
    MUSIC_SEARCH_TITLE,
    MUSIC_SEARCH_ARTIST,
    MUSIC_SEARCH_ALBUM,
    MUSIC_SEARCH_GENRE,
    MUSIC_SEARCH_SCOPES
} music_search_scope_t;

typedef struct {
    size_t count;
    bool has_first;
    char first_path[1024];
    sonix_tags_t first_tags;
} music_search_probe_t;

bool music_library_open(music_library_t *library, const char *directory, const char *initial);
bool music_library_open_recordings(music_library_t *library,const char *directory);
bool music_library_begin_async(music_library_t *library, const char *directory);
bool music_library_begin_async_ex(music_library_t *library, const char *directory, bool force);
bool music_library_rescan_async(music_library_t *library, const char *directory, bool force);
void music_library_cancel_async(music_library_t *library);
void music_library_copy_progress(music_library_t *library, lib_scan_stage_t *stage_out,
                                 unsigned *done_out, unsigned *total_out,
                                 char *msg_out, size_t msg_sz);
void music_library_close(music_library_t *library);

const char *music_basename(const char *path);
void music_display_title(const char *path, const sonix_tags_t *tags, char *out, size_t size);
bool music_library_copy_track(music_library_t *library, size_t index,
                              char *path_out, size_t path_cap, sonix_tags_t *tags_out);
ssize_t music_library_find_path(music_library_t *library, const char *path);

ssize_t music_cue_whole_index(music_library_t *library,const char *directory);
bool music_browser_open(music_library_t *library, const char *directory,
                        music_browser_t *browser);
void music_browser_close(music_browser_t *browser);

bool music_groups_build(music_library_t *library, music_group_kind_t kind,
                        music_group_list_t *out);
void music_groups_close(music_group_list_t *list);

bool music_filter_all(music_library_t *library, music_index_list_t *out);
bool music_filter_folder(music_library_t *library, const char *dir_prefix, music_index_list_t *out);
bool music_filter_group(music_library_t *library, music_group_kind_t kind,
                        const char *group_name, music_index_list_t *out);
bool music_filter_search(music_library_t *library, const char *query, music_index_list_t *out);
size_t music_search_count(music_library_t *library, const char *query);
bool music_filter_search_scope(music_library_t *library, const char *query,
                               music_search_scope_t scope, music_index_list_t *out);
size_t music_search_count_scope(music_library_t *library, const char *query,
                                music_search_scope_t scope);
void music_search_probe_scope(music_library_t *library, const char *query,
                              music_search_scope_t scope, music_search_probe_t *out);
unsigned music_save_playlist(music_library_t *lib, const music_index_list_t *items);
bool music_playlist_normalize_name(const char *raw, const char *fallback_ext,
                                   char *out, size_t out_sz);
bool music_playlist_next_default_name(music_library_t *lib, char *out, size_t out_sz);
bool music_playlist_save_named(music_library_t *lib, const music_index_list_t *items,
                               const char *raw_name, char *saved_out, size_t saved_sz);
bool music_playlist_create_empty(music_library_t *lib, const char *raw_name,
                                 char *created_out, size_t created_sz);
bool music_playlist_rename(music_library_t *lib, const char *old_name,
                           const char *new_raw, char *renamed_out, size_t renamed_sz);
bool music_playlist_delete(music_library_t *lib, const char *name);
bool music_playlist_write(music_library_t *lib, const char *name,
                          const music_index_list_t *items);
bool music_playlist_add_track(music_library_t *lib, const char *name, size_t track_index);
bool music_playlist_add_items(music_library_t *lib,const char *name,const music_index_list_t *items);
bool music_playlist_remove_at(music_library_t *lib, const char *name, size_t pos);
bool music_playlist_move_at(music_library_t *lib, const char *name, size_t pos, int dir);
void music_index_list_close(music_index_list_t *list);

#endif
