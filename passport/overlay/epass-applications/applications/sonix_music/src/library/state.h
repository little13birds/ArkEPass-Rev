#ifndef PASSPORT_SONIX_STATE_H
#define PASSPORT_SONIX_STATE_H

#include "audio.h"
#include "vis.h"

#include <stdbool.h>
#include <stddef.h>

typedef struct {
    char *path;
    unsigned count;
} sonix_playcount_t;

typedef enum {
    SONIX_RESUME_OFF = 0,
    SONIX_RESUME_PAUSED,
    SONIX_RESUME_PLAY,
    SONIX_RESUME_COUNT
} sonix_resume_mode_t;

typedef struct {
    char dir[256];
    unsigned volume;
    play_mode_t play_mode;
    bool force_16bit;
    bool cover_visible;
    sonix_vis_mode_t vis_mode;
    bool lyrics_visible;
    sonix_resume_mode_t resume_mode;
    unsigned startup_vol_cap;
    bool rg_enabled;
    unsigned vis_fps_cap;
    int vis_delay_ms;
    unsigned queue_idx;
    char last_browser_dir[1024];
    char last_track[1024];
    unsigned last_ms;

    char **favs;
    size_t fav_count;
    size_t fav_cap;

    sonix_playcount_t *counts;
    size_t count_len;
    size_t count_cap;
} sonix_state_t;

void sonix_state_init(sonix_state_t *state, const char *dir);
void sonix_state_free(sonix_state_t *state);
void sonix_state_copy_cfg(sonix_state_t *dst, const sonix_state_t *src);
void sonix_state_load(sonix_state_t *state);
bool sonix_state_save_cfg(const sonix_state_t *state);
bool sonix_state_save_favs(const sonix_state_t *state);
bool sonix_state_save_counts(const sonix_state_t *state);

bool sonix_state_is_fav(const sonix_state_t *state, const char *path);
bool sonix_state_toggle_fav(sonix_state_t *state, const char *path);

unsigned sonix_state_get_playcount(const sonix_state_t *state, const char *path);
void sonix_state_inc_playcount(sonix_state_t *state, const char *path);

bool sonix_state_save_queue(const sonix_state_t *state, char *const *paths, size_t count);
size_t sonix_state_load_queue(const sonix_state_t *state, char ***paths_out);
void sonix_state_free_queue(char **paths, size_t count);

char **sonix_state_clone_favs(const sonix_state_t *state, size_t *count_out);
void sonix_state_free_favs(char **favs, size_t count);
sonix_playcount_t *sonix_state_clone_counts(const sonix_state_t *state, size_t *count_out);
void sonix_state_free_counts(sonix_playcount_t *counts, size_t count);
bool sonix_state_save_favs_list(const char *dir, char *const *favs, size_t count);
bool sonix_state_save_counts_list(const char *dir, const sonix_playcount_t *counts, size_t count);

#endif
