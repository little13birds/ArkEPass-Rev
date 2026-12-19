#define _POSIX_C_SOURCE 200809L
#include "library.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

const char *music_basename(const char *path)
{
    const char *slash = strrchr(path, '/');
    return slash ? slash + 1 : path;
}

static bool supported_name(const char *name)
{
    const char *ext = strrchr(name, '.');
    return ext && (!strcasecmp(ext, ".wav") || !strcasecmp(ext, ".mp3") ||
                   !strcasecmp(ext, ".flac"));
}

static int track_order(const void *a, const void *b)
{
    const char *const *left = a;
    const char *const *right = b;
    int order = strcasecmp(*left, *right);
    return order ? order : strcmp(*left, *right);
}

void music_library_close(music_library_t *library)
{
    for (size_t i = 0; i < library->count; ++i)
        free(library->tracks[i]);
    free(library->tracks);
    *library = (music_library_t){0};
}

bool music_library_open(music_library_t *library, const char *directory, const char *initial)
{
    DIR *dir = opendir(directory);
    if (!dir)
        return false;

    size_t capacity = 0;
    struct dirent *item;
    while ((item = readdir(dir))) {
        if (item->d_name[0] == '.' || !supported_name(item->d_name))
            continue;
        struct stat info;
        if (fstatat(dirfd(dir), item->d_name, &info, 0) != 0 || !S_ISREG(info.st_mode))
            continue;
        if (library->count == capacity) {
            capacity = capacity ? 2 * capacity : 16;
            char **tracks = realloc(library->tracks, capacity * sizeof(*tracks));
            if (!tracks)
                goto no_memory;
            library->tracks = tracks;
        }
        size_t length = strlen(directory) + strlen(item->d_name) + 2;
        char *path = malloc(length);
        if (!path)
            goto no_memory;
        snprintf(path, length, "%s/%s", directory, item->d_name);
        library->tracks[library->count++] = path;
    }
    closedir(dir);
    if (library->count > 1)
        qsort(library->tracks, library->count, sizeof(*library->tracks), track_order);

    for (size_t i = 0; initial && i < library->count; ++i) {
        if (!strcmp(music_basename(library->tracks[i]), music_basename(initial))) {
            library->selected = i;
            break;
        }
    }
    return true;

no_memory:
    closedir(dir);
    music_library_close(library);
    return false;
}
