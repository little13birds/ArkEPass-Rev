#define _POSIX_C_SOURCE 200809L
#include "state.h"
#include "sonix_paths.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static void ensure_dir(const char *path)
{
    struct stat st;
    if (stat(path, &st) == 0)
        return;
    mkdir(path, 0755);
}

static void trim_crlf(char *line)
{
    size_t n = strlen(line);
    while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r'))
        line[--n] = '\0';
}

static void fsync_dir(const char *dir)
{
    int dfd = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (dfd >= 0) {
        (void)fsync(dfd);
        close(dfd);
    }
}

static bool write_atomic_stream(const char *dir, const char *name,
                                bool (*emit)(FILE *fp, const void *ctx),
                                const void *ctx)
{
    if (!dir || !dir[0] || !name || !name[0] || !emit)
        return false;
    ensure_dir(dir);
    char path[320], tmp[320];
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    snprintf(tmp, sizeof(tmp), "%s/%s.tmp", dir, name);
    FILE *fp = fopen(tmp, "wb");
    if (!fp)
        return false;
    bool ok = emit(fp, ctx) && fflush(fp) == 0 && fsync(fileno(fp)) == 0;
    if (fclose(fp) != 0)
        ok = false;
    if (!ok || rename(tmp, path) != 0) {
        (void)remove(tmp);
        return false;
    }
    fsync_dir(dir);
    return true;
}

void sonix_state_copy_cfg(sonix_state_t *dst, const sonix_state_t *src)
{
    *dst = *src;
    dst->favs = NULL;
    dst->fav_count = 0;
    dst->fav_cap = 0;
    dst->counts = NULL;
    dst->count_len = 0;
    dst->count_cap = 0;
}

void sonix_state_init(sonix_state_t *state, const char *dir)
{
    memset(state, 0, sizeof(*state));
    snprintf(state->dir, sizeof(state->dir), "%s", dir && dir[0] ? dir : SONIX_DATA_DIR);
    state->volume = 10;
    state->play_mode = PLAY_MODE_NORMAL;
    state->cover_visible = true;
    state->vis_mode = VIS_MODE_OFF;
    state->lyrics_visible = false;
    state->resume_mode = SONIX_RESUME_PAUSED;
    state->startup_vol_cap = 0;
    state->rg_enabled = false;
    state->vis_fps_cap = 30;
    state->vis_delay_ms = -1;
}

void sonix_state_free(sonix_state_t *state)
{
    if (!state)
        return;
    for (size_t i = 0; i < state->fav_count; ++i)
        free(state->favs[i]);
    free(state->favs);
    for (size_t i = 0; i < state->count_len; ++i)
        free(state->counts[i].path);
    free(state->counts);
    memset(state, 0, sizeof(*state));
}

void sonix_state_load(sonix_state_t *state)
{
    static const char *const tmp_names[] = {
        "state.cfg.tmp", "favs.txt.tmp", "counts.txt.tmp", "queue.txt.tmp"
    };
    char path[320];
    for (size_t i = 0; i < sizeof(tmp_names) / sizeof(tmp_names[0]); ++i) {
        snprintf(path, sizeof(path), "%s/%s", state->dir, tmp_names[i]);
        (void)remove(path);
    }
    snprintf(path, sizeof(path), "%s/state.cfg", state->dir);
    FILE *fp = fopen(path, "r");
    if (fp) {
        char line[1152];
        while (fgets(line, sizeof(line), fp)) {
            trim_crlf(line);
            if (!strncmp(line, "volume=", 7)) {
                unsigned v = (unsigned)strtoul(line + 7, NULL, 10);
                if (v <= 100)
                    state->volume = v;
            } else if (!strncmp(line, "play_mode=", 10)) {
                unsigned m = (unsigned)strtoul(line + 10, NULL, 10);
                if (m < PLAY_MODE_COUNT)
                    state->play_mode = (play_mode_t)m;
            } else if (!strncmp(line, "force_16bit=", 12)) {
                state->force_16bit = strtoul(line + 12, NULL, 10) != 0;
            } else if (!strncmp(line, "cover_visible=", 14)) {
                state->cover_visible = strtoul(line + 14, NULL, 10) != 0;
            } else if (!strncmp(line, "vis_mode=", 9)) {
                unsigned vm = (unsigned)strtoul(line + 9, NULL, 10);
                if (vm < VIS_MODE_COUNT)
                    state->vis_mode = (sonix_vis_mode_t)vm;
            } else if (!strncmp(line, "lyrics_visible=", 15)) {
                state->lyrics_visible = strtoul(line + 15, NULL, 10) != 0;
            } else if (!strncmp(line, "resume_mode=", 12)) {
                unsigned rm = (unsigned)strtoul(line + 12, NULL, 10);
                if (rm < SONIX_RESUME_COUNT)
                    state->resume_mode = (sonix_resume_mode_t)rm;
            } else if (!strncmp(line, "startup_vol_cap=", 16)) {
                unsigned cap = (unsigned)strtoul(line + 16, NULL, 10);
                if (cap <= 100)
                    state->startup_vol_cap = cap;
            } else if (!strncmp(line, "rg_enabled=", 11)) {
                state->rg_enabled = strtoul(line + 11, NULL, 10) != 0;
            } else if (!strncmp(line, "vis_fps_cap=", 12)) {
                unsigned fps = (unsigned)strtoul(line + 12, NULL, 10);
                if (fps == 15 || fps == 22 || fps == 30)
                    state->vis_fps_cap = fps;
            } else if (!strncmp(line, "vis_delay_ms=", 13)) {
                int dm = (int)strtol(line + 13, NULL, 10);
                if (dm >= -1 && dm <= 300)
                    state->vis_delay_ms = dm;
            } else if (!strncmp(line, "queue_idx=", 10)) {
                state->queue_idx = (unsigned)strtoul(line + 10, NULL, 10);
            } else if (!strncmp(line, "last_browser_dir=", 17)) {
                size_t length = strnlen(line + 17, sizeof(state->last_browser_dir) - 1);
                memcpy(state->last_browser_dir, line + 17, length);
                state->last_browser_dir[length] = '\0';
            } else if (!strncmp(line, "last_ms=", 8)) {
                state->last_ms = (unsigned)strtoul(line + 8, NULL, 10);
            } else if (!strncmp(line, "last_track=", 11)) {
                size_t length = strnlen(line + 11, sizeof(state->last_track) - 1);
                memcpy(state->last_track, line + 11, length);
                state->last_track[length] = '\0';
            }
        }
        fclose(fp);
    }

    snprintf(path, sizeof(path), "%s/favs.txt", state->dir);
    fp = fopen(path, "r");
    if (fp) {
        char line[1024];
        while (fgets(line, sizeof(line), fp)) {
            trim_crlf(line);
            if (!line[0] || sonix_state_is_fav(state, line))
                continue;
            if (state->fav_count == state->fav_cap) {
                size_t next = state->fav_cap ? state->fav_cap * 2 : 32;
                char **arr = realloc(state->favs, next * sizeof(*arr));
                if (!arr)
                    break;
                state->favs = arr;
                state->fav_cap = next;
            }
            state->favs[state->fav_count] = strdup(line);
            if (state->favs[state->fav_count])
                ++state->fav_count;
        }
        fclose(fp);
    }

    snprintf(path, sizeof(path), "%s/counts.txt", state->dir);
    fp = fopen(path, "r");
    if (fp) {
        char line[1152];
        while (fgets(line, sizeof(line), fp)) {
            trim_crlf(line);
            char *tab = strchr(line, '\t');
            if (!tab || !tab[1])
                continue;
            *tab = '\0';
            unsigned cnt = (unsigned)strtoul(line, NULL, 10);
            if (!cnt)
                continue;
            if (state->count_len == state->count_cap) {
                size_t next = state->count_cap ? state->count_cap * 2 : 32;
                sonix_playcount_t *arr = realloc(state->counts, next * sizeof(*arr));
                if (!arr)
                    break;
                state->counts = arr;
                state->count_cap = next;
            }
            char *p = strdup(tab + 1);
            if (p)
                state->counts[state->count_len++] = (sonix_playcount_t){p, cnt};
        }
        fclose(fp);
    }
}

static bool emit_cfg(FILE *fp, const void *ctx)
{
    const sonix_state_t *state = ctx;
    return fprintf(fp,
                   "volume=%u\nplay_mode=%u\nforce_16bit=%u\n"
                   "cover_visible=%u\nvis_mode=%u\nlyrics_visible=%u\n"
                   "resume_mode=%u\nstartup_vol_cap=%u\nrg_enabled=%u\n"
                   "vis_fps_cap=%u\nvis_delay_ms=%d\nqueue_idx=%u\n"
                   "last_ms=%u\nlast_browser_dir=%s\nlast_track=%s\n",
                   state->volume, (unsigned)state->play_mode,
                   state->force_16bit ? 1u : 0u,
                   state->cover_visible ? 1u : 0u, (unsigned)state->vis_mode,
                   state->lyrics_visible ? 1u : 0u,
                   (unsigned)state->resume_mode, state->startup_vol_cap,
                   state->rg_enabled ? 1u : 0u,
                   state->vis_fps_cap, state->vis_delay_ms, state->queue_idx,
                   state->last_ms, state->last_browser_dir, state->last_track) > 0;
}

bool sonix_state_save_cfg(const sonix_state_t *state)
{
    return state && write_atomic_stream(state->dir, "state.cfg", emit_cfg, state);
}

typedef struct {
    char *const *paths;
    size_t count;
} path_list_ctx_t;

static bool emit_path_list(FILE *fp, const void *ctx)
{
    const path_list_ctx_t *list = ctx;
    for (size_t i = 0; i < list->count; ++i) {
        if (list->paths[i] && list->paths[i][0] &&
            fprintf(fp, "%s\n", list->paths[i]) < 0)
            return false;
    }
    return true;
}

bool sonix_state_save_favs_list(const char *dir, char *const *favs, size_t count)
{
    path_list_ctx_t ctx = {favs, count};
    return write_atomic_stream(dir, "favs.txt", emit_path_list, &ctx);
}

bool sonix_state_save_favs(const sonix_state_t *state)
{
    return state && sonix_state_save_favs_list(state->dir, state->favs, state->fav_count);
}

typedef struct {
    const sonix_playcount_t *counts;
    size_t count;
} count_list_ctx_t;

static bool emit_counts(FILE *fp, const void *ctx)
{
    const count_list_ctx_t *list = ctx;
    for (size_t i = 0; i < list->count; ++i) {
        if (fprintf(fp, "%u\t%s\n", list->counts[i].count, list->counts[i].path) < 0)
            return false;
    }
    return true;
}

bool sonix_state_save_counts_list(const char *dir, const sonix_playcount_t *counts, size_t count)
{
    count_list_ctx_t ctx = {counts, count};
    return write_atomic_stream(dir, "counts.txt", emit_counts, &ctx);
}

bool sonix_state_save_counts(const sonix_state_t *state)
{
    return state && sonix_state_save_counts_list(state->dir, state->counts, state->count_len);
}

char **sonix_state_clone_favs(const sonix_state_t *state, size_t *count_out)
{
    if (count_out)
        *count_out = 0;
    if (!state || !state->fav_count)
        return NULL;
    char **out = calloc(state->fav_count, sizeof(*out));
    if (!out)
        return NULL;
    for (size_t i = 0; i < state->fav_count; ++i) {
        out[i] = strdup(state->favs[i] ? state->favs[i] : "");
        if (!out[i]) {
            sonix_state_free_favs(out, i);
            return NULL;
        }
    }
    if (count_out)
        *count_out = state->fav_count;
    return out;
}

void sonix_state_free_favs(char **favs, size_t count)
{
    if (!favs)
        return;
    for (size_t i = 0; i < count; ++i)
        free(favs[i]);
    free(favs);
}

sonix_playcount_t *sonix_state_clone_counts(const sonix_state_t *state, size_t *count_out)
{
    if (count_out)
        *count_out = 0;
    if (!state || !state->count_len)
        return NULL;
    sonix_playcount_t *out = calloc(state->count_len, sizeof(*out));
    if (!out)
        return NULL;
    for (size_t i = 0; i < state->count_len; ++i) {
        out[i].path = strdup(state->counts[i].path ? state->counts[i].path : "");
        out[i].count = state->counts[i].count;
        if (!out[i].path) {
            sonix_state_free_counts(out, i);
            return NULL;
        }
    }
    if (count_out)
        *count_out = state->count_len;
    return out;
}

void sonix_state_free_counts(sonix_playcount_t *counts, size_t count)
{
    if (!counts)
        return;
    for (size_t i = 0; i < count; ++i)
        free(counts[i].path);
    free(counts);
}

bool sonix_state_is_fav(const sonix_state_t *state, const char *path)
{
    if (!path)
        return false;
    for (size_t i = 0; i < state->fav_count; ++i) {
        if (!strcmp(state->favs[i], path))
            return true;
    }
    return false;
}

bool sonix_state_toggle_fav(sonix_state_t *state, const char *path)
{
    if (!path || !path[0])
        return false;
    for (size_t i = 0; i < state->fav_count; ++i) {
        if (!strcmp(state->favs[i], path)) {
            free(state->favs[i]);
            if (i + 1 < state->fav_count)
                memmove(&state->favs[i], &state->favs[i + 1],
                        (state->fav_count - i - 1) * sizeof(*state->favs));
            --state->fav_count;
            return false;
        }
    }
    if (state->fav_count == state->fav_cap) {
        size_t next = state->fav_cap ? state->fav_cap * 2 : 32;
        char **arr = realloc(state->favs, next * sizeof(*arr));
        if (!arr)
            return false;
        state->favs = arr;
        state->fav_cap = next;
    }
    char *copy = strdup(path);
    if (!copy)
        return false;
    state->favs[state->fav_count++] = copy;
    return true;
}

unsigned sonix_state_get_playcount(const sonix_state_t *state, const char *path)
{
    if (!path)
        return 0;
    for (size_t i = 0; i < state->count_len; ++i) {
        if (!strcmp(state->counts[i].path, path))
            return state->counts[i].count;
    }
    return 0;
}

void sonix_state_inc_playcount(sonix_state_t *state, const char *path)
{
    if (!path || !path[0])
        return;
    for (size_t i = 0; i < state->count_len; ++i) {
        if (!strcmp(state->counts[i].path, path)) {
            ++state->counts[i].count;
            return;
        }
    }
    if (state->count_len == state->count_cap) {
        size_t next = state->count_cap ? state->count_cap * 2 : 32;
        sonix_playcount_t *arr = realloc(state->counts, next * sizeof(*arr));
        if (!arr)
            return;
        state->counts = arr;
        state->count_cap = next;
    }
    char *copy = strdup(path);
    if (!copy)
        return;
    state->counts[state->count_len++] = (sonix_playcount_t){copy, 1};
}

bool sonix_state_save_queue(const sonix_state_t *state, char *const *paths, size_t count)
{
    if (!state)
        return false;
    path_list_ctx_t ctx = {paths, count};
    return write_atomic_stream(state->dir, "queue.txt", emit_path_list, &ctx);
}

size_t sonix_state_load_queue(const sonix_state_t *state, char ***paths_out)
{
    if (paths_out)
        *paths_out = NULL;
    if (!state || !state->dir[0] || !paths_out)
        return 0;
    char path[320];
    snprintf(path, sizeof(path), "%s/queue.txt", state->dir);
    FILE *fp = fopen(path, "r");
    if (!fp)
        return 0;
    char **arr = NULL;
    size_t count = 0, cap = 0;
    char line[1024];
    while (fgets(line, sizeof(line), fp)) {
        trim_crlf(line);
        if (!line[0])
            continue;
        if (count == cap) {
            size_t next = cap ? cap * 2 : 64;
            char **grow = realloc(arr, next * sizeof(*grow));
            if (!grow)
                break;
            arr = grow;
            cap = next;
        }
        arr[count] = strdup(line);
        if (arr[count])
            ++count;
    }
    fclose(fp);
    *paths_out = arr;
    return count;
}

void sonix_state_free_queue(char **paths, size_t count)
{
    if (!paths)
        return;
    for (size_t i = 0; i < count; ++i)
        free(paths[i]);
    free(paths);
}
