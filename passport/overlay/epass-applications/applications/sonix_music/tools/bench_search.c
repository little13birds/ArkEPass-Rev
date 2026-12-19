#define _POSIX_C_SOURCE 200809L
#include "../src/library/search_key.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static unsigned long long us(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (unsigned long long)t.tv_sec * 1000000u + t.tv_nsec / 1000u;
}

int main(void)
{
    const struct { const char *text, *query; } cases[] = {
        {"周杰伦 夜曲", "zhoujielun"},
        {"周杰伦 夜曲", "zjl"},
        {"音楽 さくら", "ongaku"},
        {"音楽 さくら", "sakura"},
        {"東京 きょう", "kyou"},
        {"YOASOBI Idol 2025", "idol2025"},
        {"超かぐや姫", "choukaguyahime"},
        {"超かぐや姫", "chaokaguyahime"},
        {"ワールドイズマイン", "warudo"},
        {"ワールドイズマイン", "waarudo"},
        {"瞬間、シンフォニー。", "shinfoni"},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        char *key = sonix_search_key(cases[i].text);
        if (!sonix_search_match(key, cases[i].query)) {
            fprintf(stderr, "FAIL %s -> %s\n", cases[i].text, cases[i].query);
            free(key);
            return 1;
        }
        free(key);
    }
    enum { SONGS = 8192, QUERIES = 1000 };
    char **keys = calloc(SONGS * 5u, sizeof(*keys));
    if (!keys) return 2;
    sonix_dicts_t dicts;
    sonix_dicts_open(&dicts);
    unsigned long long start = us();
    size_t bytes = 0;
    for (unsigned i = 0; i < SONGS; ++i) {
        char title[128];
        snprintf(title, sizeof(title), "%04u 周杰伦 夜曲|音楽 さくら|YOASOBI Idol 2025", i);
        const char *fields[] = {title, "周杰伦 夜曲", "音楽 さくら", "YOASOBI Idol 2025", "Pop"};
        for (unsigned f = 0; f < 5; ++f) {
            keys[i * 5u + f] = sonix_search_compile(&dicts, fields[f]);
            if (!keys[i * 5u + f]) return 2;
            bytes += strlen(keys[i * 5u + f]) + 1u;
        }
    }
    sonix_dicts_close(&dicts);
    unsigned long long indexed = us();
    printf("songs=%d keys_bytes=%zu index_ms=%.2f\n",
           SONGS, bytes, (indexed - start) / 1000.0);
    for (unsigned pass = 0; pass < 2; ++pass) {
        unsigned n = pass ? SONGS : 60u;
        unsigned long long found = 0;
        unsigned long long query_start = us();
        for (unsigned q = 0; q < QUERIES; ++q)
            for (unsigned i = 0; i < n; ++i)
                found += sonix_search_match(keys[i * 5u], q & 1u ? "ongaku" : "zhoujielun");
        unsigned long long searched = us();
        printf("query_songs=%u query_ms=%.3f matches=%llu\n",
               n, (searched - query_start) / (double)QUERIES / 1000.0, found);
    }
    for (unsigned i = 0; i < SONGS * 5u; ++i) free(keys[i]);
    free(keys);
    return 0;
}
