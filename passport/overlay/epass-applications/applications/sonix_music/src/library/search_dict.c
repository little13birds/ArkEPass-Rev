#define _POSIX_C_SOURCE 200809L
#include "search_dict.h"
#include "sonix_paths.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

enum {
    DICT_PAGE_SIZE = 4096,
    DICT_CACHE_PAGES = 32,
    DICT_HDR_BYTES = 24,
    DICT_MEMO_SLOTS = 512
};

struct dict_memo_entry {
    uint8_t state; /* 0 = empty, 1 = miss, 2 = hit */
    char key[44];
    char val[144];
};

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static bool pread_exact(int fd, uint64_t offset, void *buf, size_t len)
{
    uint8_t *dst = buf;
    size_t done = 0;
    while (done < len) {
        ssize_t n = pread(fd, dst + done, len - done, (off_t)(offset + done));
        if (n < 0) {
            if (errno == EINTR)
                continue;
            return false;
        }
        if (n == 0)
            return false;
        done += (size_t)n;
    }
    return true;
}

static bool cached_read(sonix_dict_t *dict, uint64_t offset, void *buf, size_t len)
{
    if (offset + len > dict->file_size)
        return false;
    uint8_t *dst = buf;
    size_t done = 0;
    while (done < len) {
        uint64_t pos = offset + done;
        uint64_t page = pos / DICT_PAGE_SIZE;
        size_t in_page = (size_t)(pos % DICT_PAGE_SIZE);
        size_t chunk = DICT_PAGE_SIZE - in_page;
        if (chunk > len - done)
            chunk = len - done;

        int slot = -1;
        uint32_t oldest_age = UINT32_MAX;
        int oldest_slot = 0;
        for (int i = 0; i < DICT_CACHE_PAGES; ++i) {
            if (dict->cache_tags[i] == page) {
                slot = i;
                break;
            }
            if (dict->cache_tags[i] == UINT64_MAX) {
                oldest_slot = i;
                oldest_age = 0;
            } else if (dict->cache_age[i] < oldest_age) {
                oldest_age = dict->cache_age[i];
                oldest_slot = i;
            }
        }
        if (slot < 0) {
            slot = oldest_slot;
            uint64_t page_off = page * DICT_PAGE_SIZE;
            size_t avail = DICT_PAGE_SIZE;
            if (page_off + avail > dict->file_size)
                avail = (size_t)(dict->file_size - page_off);
            if (!pread_exact(dict->fd, page_off,
                             dict->cache_buf + (size_t)slot * DICT_PAGE_SIZE, avail))
                return false;
            dict->cache_tags[slot] = page;
        }
        dict->cache_age[slot] = ++dict->tick;
        memcpy(dst + done,
               dict->cache_buf + (size_t)slot * DICT_PAGE_SIZE + in_page, chunk);
        done += chunk;
    }
    return true;
}

static bool open_one_dict(sonix_dict_t *dict, const char *path)
{
    memset(dict, 0, sizeof(*dict));
    dict->fd = -1;
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return false;
    struct stat st;
    if (fstat(fd, &st) != 0 || st.st_size < DICT_HDR_BYTES) {
        close(fd);
        return false;
    }
    uint8_t hdr[DICT_HDR_BYTES];
    if (!pread_exact(fd, 0, hdr, sizeof(hdr)) || memcmp(hdr, "SNDICT01", 8) != 0) {
        close(fd);
        return false;
    }
    uint32_t version = le32(hdr + 8);
    uint32_t flags = le32(hdr + 12);
    uint32_t count = le32(hdr + 16);
    uint32_t max_key = le32(hdr + 20);
    uint64_t pool_off = (uint64_t)DICT_HDR_BYTES + ((uint64_t)count + 1u) * 4u;
    if (version != 1u || (uint64_t)st.st_size < pool_off + 4u) {
        close(fd);
        return false;
    }
    uint8_t *cbuf = malloc((size_t)DICT_CACHE_PAGES * DICT_PAGE_SIZE);
    uint64_t *ctags = malloc((size_t)DICT_CACHE_PAGES * sizeof(*ctags));
    uint32_t *cage = calloc((size_t)DICT_CACHE_PAGES, sizeof(*cage));
    if (!cbuf || !ctags || !cage) {
        free(cbuf);
        free(ctags);
        free(cage);
        close(fd);
        return false;
    }
    for (int i = 0; i < DICT_CACHE_PAGES; ++i)
        ctags[i] = UINT64_MAX;
    dict->fd = fd;
    dict->version = version;
    dict->flags = flags;
    dict->count = count;
    dict->max_key_bytes = max_key;
    dict->pool_offset = pool_off;
    dict->file_size = (uint64_t)st.st_size;
    dict->cache_buf = cbuf;
    dict->cache_tags = ctags;
    dict->cache_age = cage;
    dict->memo = calloc(DICT_MEMO_SLOTS, sizeof(*dict->memo));
    return true;
}

static void close_one_dict(sonix_dict_t *dict)
{
    if (dict->fd >= 0)
        close(dict->fd);
    free(dict->cache_buf);
    free(dict->cache_tags);
    free(dict->cache_age);
    free(dict->memo);
    memset(dict, 0, sizeof(*dict));
    dict->fd = -1;
}

static bool try_open_candidates(sonix_dict_t *dict, const char *filename)
{
    const char *env_dir = getenv("SONIX_DICT_DIR");
    if (env_dir && env_dir[0]) {
        char p[512];
        snprintf(p, sizeof(p), "%s/%s", env_dir, filename);
        if (open_one_dict(dict, p))
            return true;
    }
    static const char *const dirs[] = {
        SONIX_DATA_DIR "/dict",
        "/app/sonix_music-v7/dict",
    };
    for (size_t i = 0; i < sizeof(dirs) / sizeof(dirs[0]); ++i) {
        char p[256];
        snprintf(p, sizeof(p), "%s/%s", dirs[i], filename);
        if (open_one_dict(dict, p))
            return true;
    }
    dict->fd = -1;
    return false;
}

void sonix_dicts_open(sonix_dicts_t *dicts)
{
    memset(dicts, 0, sizeof(*dicts));
    dicts->jp.fd = -1;
    dicts->zh.fd = -1;
    dicts->en.fd = -1;
    try_open_candidates(&dicts->jp, "jp.dict");
    try_open_candidates(&dicts->zh, "zh.dict");
    try_open_candidates(&dicts->en, "en.dict");
    snprintf(dicts->sig, sizeof(dicts->sig),
             "v3:%u-%llu:%u-%llu:%u-%llu",
             dicts->jp.count, (unsigned long long)dicts->jp.file_size,
             dicts->zh.count, (unsigned long long)dicts->zh.file_size,
             dicts->en.count, (unsigned long long)dicts->en.file_size);
}

void sonix_dicts_close(sonix_dicts_t *dicts)
{
    if (!dicts)
        return;
    close_one_dict(&dicts->jp);
    close_one_dict(&dicts->zh);
    close_one_dict(&dicts->en);
}

static uint32_t fnv1a(const char *s, size_t len)
{
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < len; ++i) {
        h ^= (uint8_t)s[i];
        h *= 16777619u;
    }
    return h;
}

bool sonix_dict_lookup(sonix_dict_t *dict, const char *key, char *out, size_t cap)
{
    if (!dict || dict->fd < 0 || !key || !key[0] || !out || cap == 0)
        return false;
    size_t klen = strlen(key);
    if (klen > dict->max_key_bytes)
        return false;

    dict_memo_entry_t *slot = NULL;
    if (dict->memo && klen < sizeof(dict->memo[0].key)) {
        uint32_t idx = fnv1a(key, klen) & (DICT_MEMO_SLOTS - 1u);
        slot = &dict->memo[idx];
        if (slot->state != 0 && strcmp(slot->key, key) == 0) {
            if (slot->state == 1)
                return false;
            snprintf(out, cap, "%s", slot->val);
            return true;
        }
    }

    uint32_t lo = 0;
    uint32_t hi = dict->count;
    char rec[640];
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2u;
        uint8_t pair[8];
        if (!cached_read(dict, (uint64_t)DICT_HDR_BYTES + (uint64_t)mid * 4u, pair, 8))
            return false;
        uint32_t off0 = le32(pair);
        uint32_t off1 = le32(pair + 4);
        if (off1 <= off0)
            return false;
        uint32_t rlen = off1 - off0;
        if (rlen >= sizeof(rec))
            rlen = sizeof(rec) - 1u;
        if (!cached_read(dict, dict->pool_offset + off0, rec, rlen))
            return false;
        rec[rlen] = '\0';
        int cmp = strcmp(rec, key);
        if (cmp < 0) {
            lo = mid + 1u;
        } else if (cmp > 0) {
            hi = mid;
        } else {
            size_t mk_len = strlen(rec);
            if (mk_len + 1u >= rlen)
                return false;
            const char *val = rec + mk_len + 1u;
            snprintf(out, cap, "%s", val);
            if (slot && strlen(val) < sizeof(slot->val)) {
                memcpy(slot->key, key, klen + 1u);
                memcpy(slot->val, val, strlen(val) + 1u);
                slot->state = 2;
            }
            return out[0] != '\0';
        }
    }
    if (slot) {
        memcpy(slot->key, key, klen + 1u);
        slot->val[0] = '\0';
        slot->state = 1;
    }
    return false;
}
