#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "epass_storage.h"
#include "systems.h"

/* Owned by the list; start with zero initialization and close when done. */
typedef struct {
    const emu_system_t *system;
    epass_files_t files;
    char directory[512];
    int error;
    bool opened;
} emu_rom_list_t;

/* Scan <rom_root>/<system->folder> via the shared epass_storage scanner.
 * Keeps accepted regular files only, in the scanner's stable sort order.
 * Returns false and records errno on failure; list stays empty/closed. */
bool emu_rom_list_open(emu_rom_list_t *list, const emu_system_t *system,
                       const char *rom_root);

/* Release names and return to a closed, zeroed state. Safe to call twice. */
void emu_rom_list_close(emu_rom_list_t *list);

/* Build the full path for a listed ROM. */
bool emu_rom_list_path(const emu_rom_list_t *list, size_t index, char *out,
                       size_t out_size);
