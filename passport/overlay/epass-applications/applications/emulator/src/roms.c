#include "roms.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static size_t trim_root(char *out, size_t out_size, const char *root)
{
    if (!root || !*root || out_size < 2)
        return 0;
    size_t len = strlen(root);
    while (len > 1 && root[len - 1] == '/')
        --len;
    if (len >= out_size)
        return 0;
    memcpy(out, root, len);
    out[len] = '\0';
    return len;
}

bool emu_rom_list_open(emu_rom_list_t *list, const emu_system_t *system,
                       const char *rom_root)
{
    if (!list || !system || !rom_root || !*rom_root)
        return false;
    memset(list, 0, sizeof(*list));

    char root[448];
    if (!trim_root(root, sizeof(root), rom_root))
        return false;
    int n = snprintf(list->directory, sizeof(list->directory), "%s/%s", root,
                     system->folder);
    if (n < 0 || (size_t)n >= sizeof(list->directory))
        return false;
    list->system = system;

    epass_files_t all = {0};
    if (!epass_files_scan(&all, list->directory, NULL)) {
        list->error = errno;
        return false;
    }

    size_t keep = 0;
    for (size_t i = 0; i < all.count; ++i) {
        if (emu_system_accept(system, all.names[i]))
            all.names[keep++] = all.names[i];
        else
            free(all.names[i]);
    }
    all.count = keep;
    list->files = all;
    list->opened = true;
    return true;
}

void emu_rom_list_close(emu_rom_list_t *list)
{
    if (!list)
        return;
    epass_files_clear(&list->files);
    *list = (emu_rom_list_t){0};
}

bool emu_rom_list_path(const emu_rom_list_t *list, size_t index, char *out,
                       size_t out_size)
{
    if (!list || !list->opened || !out || !out_size || index >= list->files.count)
        return false;
    int n = snprintf(out, out_size, "%s/%s", list->directory,
                     list->files.names[index]);
    return n >= 0 && (size_t)n < out_size;
}
