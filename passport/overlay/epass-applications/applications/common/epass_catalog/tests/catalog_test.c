#define _XOPEN_SOURCE 700

#include "epass_catalog.h"

#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

static void make_dir(const char *path)
{
    if (mkdir(path, 0755) != 0 && errno != EEXIST) {
        perror(path);
        exit(2);
    }
}

static void make_file(const char *path, const char *text)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    assert(fd >= 0);
    size_t length = strlen(text);
    assert(write(fd, text, length) == (ssize_t)length);
    assert(close(fd) == 0);
}

static bool accept_mp4(const char *name, void *user)
{
    const char *accept = user;
    const char *dot = strrchr(name, '.');
    return dot && !strcasecmp(dot, accept);
}

typedef struct {
    int seen;
    int abort_after;
} abort_state_t;

static bool test_abort(void *user)
{
    abort_state_t *state = user;
    return state->seen++ >= state->abort_after;
}

static void joined(char *out, size_t cap, const char *root, const char *suffix)
{
    int n = snprintf(out, cap, "%s/%s", root, suffix);
    assert(n > 0 && (size_t)n < cap);
}

int main(void)
{
    char base[] = "catalog-test-XXXXXX";
    assert(mkdtemp(base) != NULL);
    char root[1024];
    assert(snprintf(root, sizeof(root), "%s/root", base) > 0);
    make_dir(root);

    char dsub[1024], ddeep[1024], dother[1024], file[1024], idxfile[1024];
    joined(dsub, sizeof(dsub), root, "sub");
    joined(ddeep, sizeof(ddeep), root, "sub/deep");
    joined(dother, sizeof(dother), root, "other");
    make_dir(dsub);
    make_dir(ddeep);
    make_dir(dother);

    joined(file, sizeof(file), root, "a.mp4");
    make_file(file, "a");
    char *a_path = strdup(file);
    joined(file, sizeof(file), root, "sub/b.mp4");
    make_file(file, "b");
    joined(file, sizeof(file), root, "sub/deep/c.mp4");
    make_file(file, "cc");
    joined(file, sizeof(file), root, "sub/text.txt");
    make_file(file, "ignored");
    joined(file, sizeof(file), root, "other/only.txt");
    make_file(file, "ignored");
    joined(file, sizeof(file), root, ".hidden.mp4");
    make_file(file, "hidden");
    joined(file, sizeof(file), root, "sub/.hidden.mp4");
    make_file(file, "hidden");
    joined(file, sizeof(file), root, "sub/\xe4\xb8\xad\xe6\x96\x87 \xe5\x90\x8d.mp4");
    make_file(file, "unicode");
    joined(file, sizeof(file), root, "link.mp4");
    assert(symlink(a_path, file) == 0);
    joined(file, sizeof(file), root, "dangling.mp4");
    assert(symlink("missing-target.mp4", file) == 0);

    epass_catalog_t cat;
    epass_catalog_init(&cat);
    epass_catalog_scan_options_t opts = {
        .accept = accept_mp4, .accept_user = (void *)".mp4",
    };
    assert(epass_catalog_scan(&cat, root, &opts));
    assert(cat.count == 4 && !cat.truncated && !cat.cancelled);
    assert(!strcmp(cat.entries[0].relpath, "a.mp4"));
    assert(!strcmp(cat.entries[1].relpath, "sub/b.mp4"));
    assert(!strcmp(cat.entries[2].relpath, "sub/deep/c.mp4"));
    assert(!strcmp(cat.entries[3].relpath, "sub/\xe4\xb8\xad\xe6\x96\x87 \xe5\x90\x8d.mp4"));
    assert(cat.root && !strcmp(cat.root, root));
    assert(epass_catalog_find(&cat, "sub/b.mp4") == &cat.entries[1]);
    assert(epass_catalog_find(&cat, "missing.mp4") == NULL);

    epass_catalog_browse_list_t view;
    assert(epass_catalog_browse(&cat, "", &view));
    assert(view.count == 2);
    assert(view.entries[0].is_dir && !strcmp(view.entries[0].name, "sub"));
    assert(!view.entries[1].is_dir && !strcmp(view.entries[1].name, "a.mp4"));
    assert(view.entries[1].index == 0);
    epass_catalog_browse_clear(&view);

    assert(epass_catalog_browse(&cat, "sub", &view));
    assert(view.count == 3);
    assert(view.entries[0].is_dir && !strcmp(view.entries[0].name, "deep"));
    assert(!view.entries[1].is_dir && !strcmp(view.entries[1].name, "b.mp4") &&
           view.entries[1].index == 1);
    assert(!view.entries[2].is_dir && view.entries[2].index == 3);
    epass_catalog_browse_clear(&view);
    assert(epass_catalog_browse(&cat, "sub/deep", &view));
    assert(view.count == 1 && view.entries[0].index == 2);
    epass_catalog_browse_clear(&view);
    assert(!epass_catalog_browse(&cat, "../root", &view));
    assert(!epass_catalog_browse(&cat, "/etc", &view));
    assert(!epass_catalog_browse(&cat, "sub/../sub", &view));
    assert(epass_catalog_browse(&cat, "missing", &view) && view.count == 0);
    epass_catalog_browse_clear(&view);

    size_t *indices = NULL, count = 0;
    assert(epass_catalog_collect_folder(&cat, "sub", &indices, &count));
    assert(count == 3 && indices[0] == 1 && indices[1] == 2 && indices[2] == 3);
    epass_catalog_free_indices(indices);
    assert(epass_catalog_collect_folder(&cat, "", &indices, &count));
    assert(count == 4);
    epass_catalog_free_indices(indices);

    struct stat st;
    assert(stat(a_path, &st) == 0);
    assert(epass_catalog_entry_current(&cat.entries[0], &st));
    struct timespec times[2] = {{st.st_atim.tv_sec + 10, 0}, {st.st_mtim.tv_sec + 10, 123456789}};
    assert(utimensat(AT_FDCWD, a_path, times, 0) == 0);
    assert(stat(a_path, &st) == 0);
    assert(!epass_catalog_entry_current(&cat.entries[0], &st));
    assert(epass_catalog_scan(&cat, root, &opts));
    assert(cat.entries[0].mtime_nsec == 123456789 && cat.entries[0].mtime_sec == times[1].tv_sec);

    char cache[1024];
    joined(cache, sizeof(cache), base, "index.bin");
    assert(epass_catalog_save(&cat, cache));
    epass_catalog_t loaded;
    epass_catalog_init(&loaded);
    assert(epass_catalog_load(&loaded, root, cache));
    assert(loaded.count == cat.count);
    for (size_t i = 0; i < cat.count; ++i) {
        assert(!strcmp(loaded.entries[i].relpath, cat.entries[i].relpath));
        assert(loaded.entries[i].size == cat.entries[i].size);
        assert(loaded.entries[i].mtime_sec == cat.entries[i].mtime_sec);
        assert(loaded.entries[i].mtime_nsec == cat.entries[i].mtime_nsec);
    }
    epass_catalog_clear(&loaded);

    joined(idxfile, sizeof(idxfile), base, "garbage.bin");
    make_file(idxfile, "not a catalog");
    // A failed load keeps the previous catalog intact.
    assert(epass_catalog_load(&loaded, root, cache));
    assert(!epass_catalog_load(&loaded, root, idxfile));
    assert(loaded.count == cat.count && loaded.root != NULL);
    epass_catalog_clear(&loaded);
    epass_catalog_init(&loaded);
    assert(!epass_catalog_load(&loaded, root, idxfile));
    assert(loaded.count == 0 && loaded.root == NULL && loaded.entries == NULL);

    epass_catalog_scan_options_t limited = opts;
    limited.max_entries = 2;
    assert(epass_catalog_scan(&loaded, root, &limited));
    assert(loaded.count == 2 && loaded.truncated);
    epass_catalog_clear(&loaded);

    limited = opts;
    limited.max_depth = 1;
    assert(epass_catalog_scan(&loaded, root, &limited));
    assert(loaded.count == 3 && loaded.truncated);
    epass_catalog_clear(&loaded);

    abort_state_t abort_state = {.abort_after = 0};
    limited = opts;
    limited.aborted = test_abort;
    limited.abort_user = &abort_state;
    assert(epass_catalog_scan(&loaded, root, &limited));
    assert(loaded.cancelled && loaded.count == 0);
    epass_catalog_clear(&loaded);
    assert(!epass_catalog_scan(&loaded, "/no/such/catalog/root", &opts));

    epass_catalog_clear(&cat);
    char cleanup[1200];
    assert(snprintf(cleanup, sizeof(cleanup), "rm -rf '%s'", base) > 0);
    (void)system(cleanup);
    puts("epass_catalog_test: PASS");
    return 0;
}
