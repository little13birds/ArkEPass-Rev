#define _POSIX_C_SOURCE 200809L
#include "epass_storage.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

static int by_name(const void *a, const void *b)
{
    const char *left = *(char *const *)a;
    const char *right = *(char *const *)b;
    int order = strcasecmp(left, right);
    return order ? order : strcmp(left, right);
}

void epass_files_clear(epass_files_t *files)
{
    for (size_t i = 0; i < files->count; ++i)
        free(files->names[i]);
    free(files->names);
    *files = (epass_files_t){0};
}

/* As in Next media_files, publish only a complete scan. This API starts at a
 * directory, skips symlinks, and preserves the F1C player's sort order. */
bool epass_files_scan(epass_files_t *out, const char *dir, bool (*accept)(const char *))
{
    DIR *d = opendir(dir);
    if (!d)
        return false;
    epass_files_t list = {0};
    size_t capacity = 0;
    for (;;) {
        errno = 0;
        struct dirent *entry = readdir(d);
        if (!entry) {
            if (errno)
                goto fail;
            break;
        }
        const char *name = entry->d_name;
        if (*name == '.' || (accept && !accept(name)))
            continue;
        struct stat st;
        if (fstatat(dirfd(d), name, &st, AT_SYMLINK_NOFOLLOW)) {
            if (errno == ENOENT)
                continue;
            goto fail;
        }
        if (!S_ISREG(st.st_mode))
            continue;
        if (list.count == capacity) {
            if (capacity > SIZE_MAX / sizeof(char *) / 2)
                goto fail;
            capacity = capacity ? capacity * 2 : 32;
            char **next = realloc(list.names, capacity * sizeof(*next));
            if (!next)
                goto fail;
            list.names = next;
        }
        char *copy = strdup(name);
        if (!copy)
            goto fail;
        list.names[list.count++] = copy;
    }
    closedir(d);
    if (list.count > 1)
        qsort(list.names, list.count, sizeof(*list.names), by_name);
    epass_files_clear(out);
    *out = list;
    return true;
fail:
    closedir(d);
    epass_files_clear(&list);
    return false;
}

/* Keep a valid previous file when writing, syncing or renaming fails. */
bool epass_replace_file(const char *path, const void *data, size_t length)
{
    char *tmp = malloc(strlen(path) + sizeof(".XXXXXX"));
    if (!tmp)
        return false;
    sprintf(tmp, "%s.XXXXXX", path);
    int fd = mkstemp(tmp);
    if (fd < 0) {
        free(tmp);
        return false;
    }
    const unsigned char *p = data;
    while (length) {
        ssize_t n = write(fd, p, length);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            break;
        p += n;
        length -= (size_t)n;
    }
    bool ok = !length && fsync(fd) == 0;
    if (close(fd) || !ok || rename(tmp, path)) {
        unlink(tmp);
        ok = false;
    }
    free(tmp);
    return ok;
}

bool epass_app_resource(char *out, size_t size, const char *filename)
{
    if (!out || size < 2 || !filename || !*filename || strchr(filename, '/') ||
        !strcmp(filename, ".") || !strcmp(filename, ".."))
        return false;
    ssize_t n = readlink("/proc/self/exe", out, size - 1);
    if (n <= 0 || (size_t)n >= size - 1)
        return false;
    out[n] = 0;
    char *base = strrchr(out, '/');
    if (!base || strlen(filename) >= size - (size_t)(base + 1 - out))
        return false;
    strcpy(base + 1, filename);
    return true;
}
