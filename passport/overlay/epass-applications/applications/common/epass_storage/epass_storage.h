#pragma once

#include <stdbool.h>
#include <stddef.h>

/* Names are owned by the list. Use an initially zeroed list. */
typedef struct {
    char **names;
    size_t count;
} epass_files_t;

bool epass_files_scan(epass_files_t *out, const char *dir, bool (*accept)(const char *));
void epass_files_clear(epass_files_t *files);
bool epass_replace_file(const char *path, const void *data, size_t length);
bool epass_app_resource(char *out, size_t size, const char *filename);
