#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifndef EBOOK_DIR
#define EBOOK_DIR "/sd/ebook"
#endif
#define EBOOK_PREFS_FILE EBOOK_DIR "/.ebook-prefs"
#define EBOOK_RECENT_FILE EBOOK_DIR "/.ebook-recent"
#define EBOOK_STATE_DIR EBOOK_DIR "/.ebook_state"

#define EBOOK_NAME_MAX 256
#define EBOOK_LOCATION_MAX 192
#define EBOOK_BOOKMARK_LABEL_MAX 128
#define EBOOK_MAX_BOOKMARKS 16
#define EBOOK_MAX_RECENTS 16
#define EBOOK_FONT_CHOICE_COUNT 4

typedef enum {
    EBOOK_THEME_DAY = 0,
    EBOOK_THEME_NIGHT,
    EBOOK_THEME_EYE
} ebook_theme_t;

typedef enum {
    EBOOK_RESUME_ASK = 0,
    EBOOK_RESUME_AUTO,
    EBOOK_RESUME_NEVER
} ebook_resume_t;

typedef struct {
    uint8_t font_index;
    uint8_t theme;
    uint8_t brightness; /* 1..9 */
    uint8_t resume;
} ebook_prefs_t;

typedef struct {
    char name[EBOOK_NAME_MAX];
    long long bytes;
    long long mtime;
} ebook_book_id_t;

typedef struct {
    char name[EBOOK_NAME_MAX];
    long long bytes;
    long long mtime;
    unsigned percent;
} ebook_recent_t;

typedef struct {
    ebook_recent_t items[EBOOK_MAX_RECENTS];
    size_t count;
} ebook_recent_list_t;

typedef struct {
    char location[EBOOK_LOCATION_MAX];
    char label[EBOOK_BOOKMARK_LABEL_MAX];
} ebook_bookmark_t;

typedef struct {
    /* valid: the state file matched the current file identity and has a usable
     * page/location. Bookmarks may still be loaded when valid is false. */
    bool valid;
    long long bytes;
    long long mtime;
    unsigned page;
    unsigned pages;
    unsigned percent;
    char location[EBOOK_LOCATION_MAX]; /* opaque engine token, may be empty */
    int bookmark_count;
    ebook_bookmark_t bookmarks[EBOOK_MAX_BOOKMARKS];
} ebook_progress_t;

typedef enum {
    EBOOK_BOOKMARK_ADDED = 0,
    EBOOK_BOOKMARK_DUPLICATE,
    EBOOK_BOOKMARK_FULL,
    EBOOK_BOOKMARK_INVALID
} ebook_bookmark_add_result_t;

/* All state writes use epass_replace_file (temp + fsync + rename). */
bool ebook_storage_prepare(void);

void ebook_prefs_defaults(ebook_prefs_t *prefs);
bool ebook_prefs_load(ebook_prefs_t *prefs);
bool ebook_prefs_save(const ebook_prefs_t *prefs);
unsigned ebook_pref_font_px(const ebook_prefs_t *prefs);
unsigned ebook_font_px_for_index(int index);

void ebook_book_id_clear(ebook_book_id_t *id);
bool ebook_book_id_from_path(const char *path, ebook_book_id_t *id);

void ebook_recent_clear(ebook_recent_list_t *list);
void ebook_recent_load(ebook_recent_list_t *list);
bool ebook_recent_save(const ebook_recent_list_t *list);
bool ebook_recent_touch(ebook_recent_list_t *list, const ebook_book_id_t *id, unsigned percent);
bool ebook_recent_remove(ebook_recent_list_t *list, size_t index);

void ebook_progress_init(ebook_progress_t *progress);
bool ebook_progress_load(const char *path, ebook_progress_t *progress);
bool ebook_progress_save(const char *path, const ebook_progress_t *progress);
ebook_bookmark_add_result_t ebook_bookmark_add(ebook_progress_t *progress,
                                               const char *location, const char *label);
bool ebook_bookmark_remove(ebook_progress_t *progress, int index);
