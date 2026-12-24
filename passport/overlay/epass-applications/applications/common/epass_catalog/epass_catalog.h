#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/stat.h>
#include <sys/types.h>

/* Generic, app-agnostic directory catalog.
 *
 * Entries are regular files below a root directory, stored as paths relative
 * to that root. Hidden entries and symlinks are skipped by the scanner.
 * The directory view used by a UI is derived from these paths (like the
 * music player's file browser); it never calls opendir on the visible
 * folder. The small on-disk cache is disposable: callers rebuild it after a
 * miss, corruption, format change, or explicit rescan.
 */

typedef struct {
    char *relpath;
    uint64_t size;
    int64_t mtime_sec;
    int64_t mtime_nsec;
} epass_catalog_entry_t;

typedef struct {
    char *root;
    epass_catalog_entry_t *entries;
    size_t count;
    bool truncated;
    bool cancelled;
} epass_catalog_t;

typedef bool (*epass_catalog_accept_fn)(const char *name, void *user);
typedef bool (*epass_catalog_abort_fn)(void *user);
typedef void (*epass_catalog_found_fn)(void *user, size_t count, const char *relpath);

typedef struct {
    /* 0 selects the defaults: depth 16, at most 4096 accepted files. */
    int max_depth;
    size_t max_entries;
    epass_catalog_accept_fn accept;
    void *accept_user;
    epass_catalog_abort_fn aborted;
    void *abort_user;
    epass_catalog_found_fn found;
    void *found_user;
} epass_catalog_scan_options_t;

typedef struct {
    char *name;
    bool is_dir;
    /* File entry for is_dir=false; SIZE_MAX for directories. */
    size_t index;
} epass_catalog_browse_entry_t;

typedef struct {
    epass_catalog_browse_entry_t *entries;
    size_t count;
} epass_catalog_browse_list_t;

void epass_catalog_init(epass_catalog_t *catalog);
void epass_catalog_clear(epass_catalog_t *catalog);

/* Replace *out only after a complete scan (or a successful cache load).
 * The caller initializes *out first; failures leave the old catalog intact. */
bool epass_catalog_scan(epass_catalog_t *out, const char *root,
                        const epass_catalog_scan_options_t *options);
bool epass_catalog_load(epass_catalog_t *out, const char *root, const char *cache_path);
bool epass_catalog_save(const epass_catalog_t *catalog, const char *cache_path);

const epass_catalog_entry_t *epass_catalog_find(const epass_catalog_t *catalog,
                                                const char *relpath);
bool epass_catalog_entry_current(const epass_catalog_entry_t *entry, const struct stat *st);
bool epass_catalog_full_path(const epass_catalog_t *catalog, size_t index,
                             char *out, size_t capacity);

/* Build the immediate children of dir_rel ("" is the catalog root). */
bool epass_catalog_browse(const epass_catalog_t *catalog, const char *dir_rel,
                          epass_catalog_browse_list_t *out);
void epass_catalog_browse_clear(epass_catalog_browse_list_t *list);

/* All file indices below dir_rel (recursive), sorted by path. */
bool epass_catalog_collect_folder(const epass_catalog_t *catalog, const char *dir_rel,
                                  size_t **indices, size_t *count);
void epass_catalog_free_indices(size_t *indices);
