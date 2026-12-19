#ifndef SONIX_SEARCH_DICT_H
#define SONIX_SEARCH_DICT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct dict_memo_entry dict_memo_entry_t;

typedef struct {
    int fd;
    uint32_t version;
    uint32_t flags;
    uint32_t count;
    uint32_t max_key_bytes;
    uint64_t pool_offset;
    uint64_t file_size;
    uint8_t *cache_buf;
    uint64_t *cache_tags;
    uint32_t *cache_age;
    uint32_t tick;
    dict_memo_entry_t *memo;
} sonix_dict_t;

typedef struct {
    sonix_dict_t jp;
    sonix_dict_t zh;
    sonix_dict_t en;
    char sig[128];
} sonix_dicts_t;

void sonix_dicts_open(sonix_dicts_t *dicts);
void sonix_dicts_close(sonix_dicts_t *dicts);

/* Looks up exact UTF-8 key in a single dictionary and writes `val1|val2...`
 * into `out`. Returns false if not found or dictionary is not loaded. */
bool sonix_dict_lookup(sonix_dict_t *dict, const char *key, char *out, size_t cap);

#endif
