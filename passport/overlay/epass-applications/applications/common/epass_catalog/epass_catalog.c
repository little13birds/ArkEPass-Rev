#define _POSIX_C_SOURCE 200809L

#include "epass_catalog.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#define CATALOG_DEFAULT_DEPTH 16
#define CATALOG_DEFAULT_MAX_ENTRIES 4096
#define CATALOG_MAX_CACHE_ENTRIES 1000000u
#define CATALOG_MAX_CACHE_PATH 4096u

typedef struct {
    epass_catalog_t *out;
    const epass_catalog_scan_options_t *opts;
    int max_depth;
    size_t max_entries;
    size_t capacity;
    bool cancelled;
    bool failed;
} scan_state_t;

static int path_order(const void *a, const void *b)
{
    const epass_catalog_entry_t *left = a;
    const epass_catalog_entry_t *right = b;
    int order = strcasecmp(left->relpath, right->relpath);
    return order ? order : strcmp(left->relpath, right->relpath);
}

void epass_catalog_init(epass_catalog_t *catalog)
{
    if (catalog)
        memset(catalog, 0, sizeof(*catalog));
}

void epass_catalog_clear(epass_catalog_t *catalog)
{
    if (!catalog)
        return;
    for (size_t i = 0; i < catalog->count; ++i)
        free(catalog->entries[i].relpath);
    free(catalog->entries);
    free(catalog->root);
    memset(catalog, 0, sizeof(*catalog));
}

static char *normal_root(const char *root)
{
    if (!root || !*root)
        return NULL;
    size_t len = strlen(root);
    while (len > 1 && root[len - 1] == '/')
        --len;
    char *copy = malloc(len + 1);
    if (!copy)
        return NULL;
    memcpy(copy, root, len);
    copy[len] = 0;
    return copy;
}

/* Relative paths in the catalog are always slash-separated, without a
 * leading slash and without empty, "." or ".." components. */
static bool valid_relpath(const char *path)
{
    if (!path || !*path || path[0] == '/')
        return false;
    const char *p = path;
    for (;;) {
        const char *slash = strchr(p, '/');
        size_t len = slash ? (size_t)(slash - p) : strlen(p);
        if (!len || (len == 1 && p[0] == '.') ||
            (len == 2 && p[0] == '.' && p[1] == '.'))
            return false;
        if (!slash)
            return true;
        p = slash + 1;
    }
}

static bool clean_dir_arg(const char *in, char *out, size_t capacity)
{
    if (!in)
        in = "";
    size_t len = strlen(in);
    while (len > 0 && in[len - 1] == '/')
        --len;
    if (len == 0) {
        if (!capacity)
            return false;
        out[0] = 0;
        return true;
    }
    if (len >= capacity || in[0] == '/')
        return false;
    memcpy(out, in, len);
    out[len] = 0;
    return valid_relpath(out);
}

static char *join_rel(const char *dir, const char *name)
{
    size_t a = dir ? strlen(dir) : 0;
    size_t b = strlen(name);
    char *path = malloc(a + b + (a ? 2 : 1));
    if (!path)
        return NULL;
    if (a)
        snprintf(path, a + b + 2, "%s/%s", dir, name);
    else
        memcpy(path, name, b + 1);
    return path;
}

static bool scan_dir(scan_state_t *state, int fd, const char *rel, int depth)
{
    DIR *dir = fdopendir(fd);
    if (!dir) {
        close(fd);
        return false;
    }
    bool okay = true;
    struct dirent *de;
    while ((de = readdir(dir))) {
        if (state->opts->aborted && state->opts->aborted(state->opts->abort_user)) {
            state->cancelled = true;
            break;
        }
        if (de->d_name[0] == '.')
            continue;
        struct stat st;
        if (fstatat(dirfd(dir), de->d_name, &st, AT_SYMLINK_NOFOLLOW) != 0)
            continue;
        if (S_ISDIR(st.st_mode)) {
            if (depth >= state->max_depth) {
                state->out->truncated = true;
                continue;
            }
            int child = openat(dirfd(dir), de->d_name,
                               O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
            if (child < 0)
                continue;
            char *child_rel = join_rel(rel, de->d_name);
            if (!child_rel) {
                close(child);
                okay = false;
                break;
            }
            okay = scan_dir(state, child, child_rel, depth + 1);
            free(child_rel);
            if (!okay)
                break;
        } else if (S_ISREG(st.st_mode)) {
            if (state->opts->accept &&
                !state->opts->accept(de->d_name, state->opts->accept_user))
                continue;
            if (state->out->count >= state->max_entries) {
                state->out->truncated = true;
                continue;
            }
            if (state->out->count == state->capacity) {
                size_t next = state->capacity ? state->capacity * 2 : 32;
                if (next > state->max_entries)
                    next = state->max_entries;
                epass_catalog_entry_t *grown =
                    realloc(state->out->entries, next * sizeof(*grown));
                if (!grown) {
                    okay = false;
                    break;
                }
                state->out->entries = grown;
                state->capacity = next;
            }
            char *relpath = join_rel(rel, de->d_name);
            if (!relpath) {
                okay = false;
                break;
            }
            epass_catalog_entry_t *entry = &state->out->entries[state->out->count];
            entry->relpath = relpath;
            entry->size = (uint64_t)st.st_size;
            entry->mtime_sec = (int64_t)st.st_mtim.tv_sec;
            entry->mtime_nsec = (int64_t)st.st_mtim.tv_nsec;
            state->out->count++;
            if (state->opts->found)
                state->opts->found(state->opts->found_user, state->out->count, relpath);
        }
    }
    closedir(dir);
    return okay;
}

bool epass_catalog_scan(epass_catalog_t *out, const char *root,
                        const epass_catalog_scan_options_t *options)
{
    if (!out)
        return false;
    if (!root || !*root)
        return false;
    epass_catalog_scan_options_t defaults = {0};
    if (!options)
        options = &defaults;
    epass_catalog_t build;
    epass_catalog_init(&build);
    build.root = normal_root(root);
    if (!build.root)
        return false;
    int fd = open(build.root, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) {
        epass_catalog_clear(&build);
        return false;
    }
    scan_state_t state = {
        .out = &build,
        .opts = options,
        .max_depth = options->max_depth > 0 ? options->max_depth : CATALOG_DEFAULT_DEPTH,
        .max_entries = options->max_entries ? options->max_entries : CATALOG_DEFAULT_MAX_ENTRIES,
    };
    bool okay = scan_dir(&state, fd, "", 0);
    if (!okay) {
        epass_catalog_clear(&build);
        return false;
    }
    if (build.count > 1)
        qsort(build.entries, build.count, sizeof(*build.entries), path_order);
    build.cancelled = state.cancelled;
    epass_catalog_clear(out);
    *out = build;
    return true;
}

const epass_catalog_entry_t *epass_catalog_find(const epass_catalog_t *catalog,
                                                const char *relpath)
{
    if (!catalog || !relpath)
        return NULL;
    size_t lo = 0, hi = catalog->count;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        int order = strcmp(catalog->entries[mid].relpath, relpath);
        if (order == 0)
            return &catalog->entries[mid];
        if (order < 0)
            lo = mid + 1;
        else
            hi = mid;
    }
    return NULL;
}

bool epass_catalog_entry_current(const epass_catalog_entry_t *entry, const struct stat *st)
{
    return entry && st && S_ISREG(st->st_mode) && entry->size == (uint64_t)st->st_size &&
           entry->mtime_sec == (int64_t)st->st_mtim.tv_sec &&
           entry->mtime_nsec == (int64_t)st->st_mtim.tv_nsec;
}

bool epass_catalog_full_path(const epass_catalog_t *catalog, size_t index,
                             char *out, size_t capacity)
{
    if (!catalog || !catalog->root || !out || !capacity || index >= catalog->count)
        return false;
    int n = snprintf(out, capacity, "%s/%s", catalog->root, catalog->entries[index].relpath);
    return n > 0 && (size_t)n < capacity;
}

static bool browse_add(epass_catalog_browse_list_t *list, size_t *capacity,
                       const char *name, size_t length, bool is_dir, size_t index)
{
    if (is_dir) {
        for (size_t i = 0; i < list->count; ++i) {
            epass_catalog_browse_entry_t *e = &list->entries[i];
            if (e->is_dir && strlen(e->name) == length && !strncmp(e->name, name, length))
                return true;
        }
    }
    if (list->count == *capacity) {
        size_t next = *capacity ? *capacity * 2 : 16;
        epass_catalog_browse_entry_t *grown =
            realloc(list->entries, next * sizeof(*grown));
        if (!grown)
            return false;
        list->entries = grown;
        *capacity = next;
    }
    char *copy = strndup(name, length);
    if (!copy)
        return false;
    list->entries[list->count++] = (epass_catalog_browse_entry_t){
        .name = copy, .is_dir = is_dir, .index = index};
    return true;
}

static int browse_order(const void *a, const void *b)
{
    const epass_catalog_browse_entry_t *left = a;
    const epass_catalog_browse_entry_t *right = b;
    if (left->is_dir != right->is_dir)
        return left->is_dir ? -1 : 1;
    int order = strcasecmp(left->name, right->name);
    return order ? order : strcmp(left->name, right->name);
}

void epass_catalog_browse_clear(epass_catalog_browse_list_t *list)
{
    if (!list)
        return;
    for (size_t i = 0; i < list->count; ++i)
        free(list->entries[i].name);
    free(list->entries);
    memset(list, 0, sizeof(*list));
}

bool epass_catalog_browse(const epass_catalog_t *catalog, const char *dir_rel,
                          epass_catalog_browse_list_t *out)
{
    if (!catalog || !out)
        return false;
    memset(out, 0, sizeof(*out));
    char dir[1024];
    if (!clean_dir_arg(dir_rel, dir, sizeof(dir)))
        return false;
    size_t dlen = strlen(dir);
    size_t capacity = 0;
    for (size_t i = 0; i < catalog->count; ++i) {
        const char *rel = catalog->entries[i].relpath;
        const char *rest;
        if (dlen) {
            if (strncmp(rel, dir, dlen) || rel[dlen] != '/')
                continue;
            rest = rel + dlen + 1;
        } else {
            rest = rel;
        }
        const char *slash = strchr(rest, '/');
        bool is_dir = slash != NULL;
        bool ok = browse_add(out, &capacity, rest, slash ? (size_t)(slash - rest) : strlen(rest),
                             is_dir, is_dir ? SIZE_MAX : i);
        if (!ok) {
            epass_catalog_browse_clear(out);
            return false;
        }
    }
    if (out->count > 1)
        qsort(out->entries, out->count, sizeof(*out->entries), browse_order);
    return true;
}

bool epass_catalog_collect_folder(const epass_catalog_t *catalog, const char *dir_rel,
                                  size_t **indices, size_t *count)
{
    if (!catalog || !indices || !count)
        return false;
    *indices = NULL;
    *count = 0;
    char dir[1024];
    if (!clean_dir_arg(dir_rel, dir, sizeof(dir)))
        return false;
    size_t dlen = strlen(dir);
    size_t cap = 0, n = 0;
    size_t *list = NULL;
    for (size_t i = 0; i < catalog->count; ++i) {
        const char *rel = catalog->entries[i].relpath;
        bool inside = dlen == 0 ||
                      (!strncmp(rel, dir, dlen) && rel[dlen] == '/');
        if (!inside)
            continue;
        if (n == cap) {
            size_t next = cap ? cap * 2 : 32;
            size_t *grown = realloc(list, next * sizeof(*grown));
            if (!grown) {
                free(list);
                return false;
            }
            list = grown;
            cap = next;
        }
        list[n++] = i;
    }
    *indices = list;
    *count = n;
    return true;
}

void epass_catalog_free_indices(size_t *indices)
{
    free(indices);
}

static const char cache_magic[8] = {'E', 'P', 'C', 'A', 'T', '1', 0, 0};

static bool write_full(int fd, const void *data, size_t size)
{
    const unsigned char *p = data;
    while (size) {
        ssize_t n = write(fd, p, size);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return false;
        p += n;
        size -= (size_t)n;
    }
    return true;
}

static bool read_full(int fd, void *data, size_t size)
{
    unsigned char *p = data;
    while (size) {
        ssize_t n = read(fd, p, size);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return false;
        p += n;
        size -= (size_t)n;
    }
    return true;
}

bool epass_catalog_save(const epass_catalog_t *catalog, const char *cache_path)
{
    if (!catalog || !cache_path || !*cache_path || catalog->count > UINT32_MAX)
        return false;
    size_t path_len = strlen(cache_path);
    char *tmp = malloc(path_len + 5);
    if (!tmp)
        return false;
    snprintf(tmp, path_len + 5, "%s.tmp", cache_path);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    bool ok = fd >= 0;
    uint32_t count = (uint32_t)catalog->count;
    if (ok)
        ok = write_full(fd, cache_magic, sizeof(cache_magic)) &&
             write_full(fd, &count, sizeof(count));
    for (size_t i = 0; ok && i < catalog->count; ++i) {
        const epass_catalog_entry_t *e = &catalog->entries[i];
        uint32_t len = (uint32_t)strlen(e->relpath);
        ok = write_full(fd, &e->size, sizeof(e->size)) &&
             write_full(fd, &e->mtime_sec, sizeof(e->mtime_sec)) &&
             write_full(fd, &e->mtime_nsec, sizeof(e->mtime_nsec)) &&
             write_full(fd, &len, sizeof(len)) &&
             (len == 0 || write_full(fd, e->relpath, len));
    }
    if (ok)
        ok = fsync(fd) == 0;
    if (fd >= 0 && close(fd) != 0)
        ok = false;
    if (ok) {
        ok = rename(tmp, cache_path) == 0;
    }
    if (!ok)
        unlink(tmp);
    free(tmp);
    return ok;
}

bool epass_catalog_load(epass_catalog_t *out, const char *root, const char *cache_path)
{
    if (!out)
        return false;
    if (!root || !*root || !cache_path || !*cache_path)
        return false;
    epass_catalog_t build;
    epass_catalog_init(&build);
    build.root = normal_root(root);
    if (!build.root)
        return false;
    int fd = open(cache_path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        epass_catalog_clear(&build);
        return false;
    }
    char magic[sizeof(cache_magic)];
    uint32_t count = 0;
    bool ok = read_full(fd, magic, sizeof(magic)) &&
              !memcmp(magic, cache_magic, sizeof(magic)) &&
              read_full(fd, &count, sizeof(count)) && count <= CATALOG_MAX_CACHE_ENTRIES;
    if (ok && count) {
        build.entries = calloc(count, sizeof(*build.entries));
        ok = build.entries != NULL;
    }
    for (uint32_t i = 0; ok && i < count; ++i) {
        epass_catalog_entry_t *e = &build.entries[i];
        uint32_t len = 0;
        ok = read_full(fd, &e->size, sizeof(e->size)) &&
             read_full(fd, &e->mtime_sec, sizeof(e->mtime_sec)) &&
             read_full(fd, &e->mtime_nsec, sizeof(e->mtime_nsec)) &&
             read_full(fd, &len, sizeof(len)) &&
             len > 0 && len < CATALOG_MAX_CACHE_PATH;
        if (ok) {
            e->relpath = malloc((size_t)len + 1);
            ok = e->relpath != NULL && read_full(fd, e->relpath, len);
            if (ok) {
                e->relpath[len] = 0;
                ok = valid_relpath(e->relpath);
            }
        }
        /* Count the slot before reading its path so a mid-entry failure is
         * also released by epass_catalog_clear(). */
        if (e->relpath)
            build.count = (size_t)i + 1;
        else
            ok = false;
    }
    if (ok) {
        unsigned char extra;
        ok = read(fd, &extra, 1) == 0;
    }
    close(fd);
    if (!ok) {
        epass_catalog_clear(&build);
        return false;
    }
    if (build.count > 1)
        qsort(build.entries, build.count, sizeof(*build.entries), path_order);
    epass_catalog_clear(out);
    *out = build;
    return true;
}
