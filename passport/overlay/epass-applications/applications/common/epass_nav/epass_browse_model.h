#pragma once

#include "epass_catalog.h"
#include "epass_storage.h"

#include <limits.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * Shared directory-browsing model. It owns the immutable-ish catalog snapshot
 * and the current directory row projection; applications add file-type
 * filters/opening actions through the catalog scan options and callbacks.
 */
typedef struct {
    epass_catalog_t catalog;
    epass_files_t files;
    bool *dir_flags;
    char browse_dir[PATH_MAX];
} epass_browse_model_t;

static inline void epass_browse_model_init(epass_browse_model_t *model)
{
    if (!model)
        return;
    memset(model, 0, sizeof(*model));
    epass_catalog_init(&model->catalog);
}

static inline void epass_browse_model_clear(epass_browse_model_t *model)
{
    if (!model)
        return;
    epass_files_clear(&model->files);
    free(model->dir_flags);
    model->dir_flags = NULL;
    epass_catalog_clear(&model->catalog);
    model->browse_dir[0] = 0;
}

static inline bool epass_browse_model_is_dir(const epass_browse_model_t *model, size_t row)
{
    return model && model->dir_flags && row < model->files.count && model->dir_flags[row];
}

/* Number of direct rows inside a directory row (0 for files/invalid rows). */
static inline size_t epass_browse_model_child_count(const epass_browse_model_t *model,
                                                    size_t row)
{
    if (!model || !epass_browse_model_is_dir(model, row))
        return 0;
    epass_catalog_browse_list_t view = {0};
    if (!epass_catalog_browse(&model->catalog, model->files.names[row], &view))
        return 0;
    size_t count = view.count;
    epass_catalog_browse_clear(&view);
    return count;
}

static inline bool epass_browse_model_enter(epass_browse_model_t *model, const char *dir_rel,
                                            size_t *selected)
{
    if (!model)
        return false;
    char dir[PATH_MAX];
    size_t dl = dir_rel ? strlen(dir_rel) : 0;
    while (dl > 0 && dir_rel[dl - 1] == '/')
        dl--;
    if (dl >= sizeof dir)
        return false;
    memcpy(dir, dir_rel ? dir_rel : "", dl);
    dir[dl] = 0;
    epass_catalog_browse_list_t view = {0};
    if (!epass_catalog_browse(&model->catalog, dir, &view))
        return false;
    epass_files_t rows = {0};
    bool *flags = calloc(view.count ? view.count : 1, sizeof(*flags));
    if (!flags) {
        epass_catalog_browse_clear(&view);
        return false;
    }
    if (view.count)
        rows.names = calloc(view.count, sizeof(*rows.names));
    if (view.count && !rows.names) {
        free(flags);
        epass_catalog_browse_clear(&view);
        return false;
    }
    for (size_t i = 0; i < view.count; ++i) {
        const char *name = view.entries[i].name;
        size_t need = dl + (dl ? 1 : 0) + strlen(name) + 2;
        char *rel = malloc(need);
        if (!rel) {
            epass_files_clear(&rows);
            free(flags);
            epass_catalog_browse_clear(&view);
            return false;
        }
        snprintf(rel, need, "%s%s%s%s", dir, dl ? "/" : "", name,
                 view.entries[i].is_dir ? "/" : "");
        rows.names[i] = rel;
        flags[i] = view.entries[i].is_dir;
    }
    rows.count = view.count;
    epass_catalog_browse_clear(&view);
    epass_files_clear(&model->files);
    free(model->dir_flags);
    model->files = rows;
    model->dir_flags = flags;
    snprintf(model->browse_dir, sizeof model->browse_dir, "%s", dir);
    if (selected)
        *selected = 0;
    return true;
}

static inline bool epass_browse_model_up(epass_browse_model_t *model, size_t *selected)
{
    if (!model || !model->browse_dir[0])
        return false;
    char old[PATH_MAX];
    snprintf(old, sizeof old, "%s", model->browse_dir);
    char *slash = strrchr(model->browse_dir, '/');
    if (slash)
        *slash = 0;
    else
        model->browse_dir[0] = 0;
    char want[PATH_MAX + 2];
    int n = snprintf(want, sizeof want, "%s/", old);
    if (!epass_browse_model_enter(model, model->browse_dir, selected))
        return false;
    for (size_t i = 0; i < model->files.count; ++i) {
        if (epass_browse_model_is_dir(model, i) && n > 0 && (size_t)n < sizeof want &&
            !strcmp(model->files.names[i], want)) {
            if (selected)
                *selected = i;
            break;
        }
    }
    return true;
}
