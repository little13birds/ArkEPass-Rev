#define _POSIX_C_SOURCE 200809L
#include "search_key.h"
#include "search_fallback.inc"

#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { MAX_SPAN = 10, RING_SZ = 16, MAX_UNIT_READS = 96 };

typedef struct {
    char *buf;
    size_t len;
    size_t cap;
} sbuf_t;

static bool sbuf_reserve(sbuf_t *b, size_t extra)
{
    if (b->len + extra + 1u <= b->cap)
        return true;
    size_t next = b->cap ? b->cap * 2u : 256u;
    while (next < b->len + extra + 1u)
        next *= 2u;
    char *nb = realloc(b->buf, next);
    if (!nb)
        return false;
    b->buf = nb;
    b->cap = next;
    return true;
}

static bool sbuf_addn(sbuf_t *b, const char *s, size_t n)
{
    if (!sbuf_reserve(b, n))
        return false;
    if (n)
        memcpy(b->buf + b->len, s, n);
    b->len += n;
    b->buf[b->len] = '\0';
    return true;
}

static bool sbuf_adds(sbuf_t *b, const char *s)
{
    return s && sbuf_addn(b, s, strlen(s));
}

static bool sbuf_addc(sbuf_t *b, char c)
{
    return sbuf_addn(b, &c, 1u);
}

static uint32_t utf8_next(const unsigned char **cursor)
{
    const unsigned char *s = *cursor;
    if (*s < 0x80) {
        ++*cursor;
        return *s;
    }
    uint32_t cp = 0;
    unsigned need = 0;
    if ((*s & 0xe0) == 0xc0) {
        cp = *s & 0x1f;
        need = 1;
    } else if ((*s & 0xf0) == 0xe0) {
        cp = *s & 0x0f;
        need = 2;
    } else if ((*s & 0xf8) == 0xf0) {
        cp = *s & 0x07;
        need = 3;
    } else {
        ++*cursor;
        return 0xfffd;
    }
    ++s;
    for (unsigned i = 0; i < need; ++i) {
        if ((*s & 0xc0) != 0x80) {
            *cursor = s;
            return 0xfffd;
        }
        cp = (cp << 6) | (*s++ & 0x3f);
    }
    *cursor = s;
    return cp;
}

static size_t cp_to_utf8(uint32_t cp, char out[5])
{
    if (cp < 0x80) {
        out[0] = (char)cp;
        out[1] = '\0';
        return 1u;
    }
    if (cp < 0x800) {
        out[0] = (char)(0xc0 | (cp >> 6));
        out[1] = (char)(0x80 | (cp & 0x3f));
        out[2] = '\0';
        return 2u;
    }
    if (cp < 0x10000) {
        out[0] = (char)(0xe0 | (cp >> 12));
        out[1] = (char)(0x80 | ((cp >> 6) & 0x3f));
        out[2] = (char)(0x80 | (cp & 0x3f));
        out[3] = '\0';
        return 3u;
    }
    out[0] = (char)(0xf0 | (cp >> 18));
    out[1] = (char)(0x80 | ((cp >> 12) & 0x3f));
    out[2] = (char)(0x80 | ((cp >> 6) & 0x3f));
    out[3] = (char)(0x80 | (cp & 0x3f));
    out[4] = '\0';
    return 4u;
}

static const char *const kana_table[] = {
    "a", "a", "i", "i", "u", "u", "e", "e", "o", "o",
    "ka", "ga", "ki", "gi", "ku", "gu", "ke", "ge", "ko", "go",
    "sa", "za", "shi", "ji", "su", "zu", "se", "ze", "so", "zo",
    "ta", "da", "chi", "ji", "tsu", "tsu", "zu", "te", "de", "to", "do",
    "na", "ni", "nu", "ne", "no", "ha", "ba", "pa", "hi", "bi", "pi",
    "fu", "bu", "pu", "he", "be", "pe", "ho", "bo", "po",
    "ma", "mi", "mu", "me", "mo",
    "ya", "ya", "yu", "yu", "yo", "yo",
    "ra", "ri", "ru", "re", "ro",
    "wa", "wa", "wi", "we", "o", "n", "vu", "ka", "ke"
};

static uint32_t to_hira(uint32_t cp)
{
    if (cp >= 0x30a1u && cp <= 0x30f6u)
        return cp - 0x60u;
    return cp;
}

static bool is_kana_cp(uint32_t cp)
{
    uint32_t h = to_hira(cp);
    return (h >= 0x3041u && h <= 0x3096u) || cp == 0x30fcu;
}

static bool is_cjk_cp(uint32_t cp)
{
    return (cp >= 0x4e00u && cp <= 0x9fffu) ||
           (cp >= 0x3400u && cp <= 0x4dbfu) ||
           (cp >= 0xf900u && cp <= 0xfaffu) ||
           cp == 0x3005u; /* 々 */
}

static const char *kana_base_romaji(uint32_t cp)
{
    uint32_t h = to_hira(cp);
    if (h < 0x3041u || h > 0x3096u || h == 0x3063u)
        return NULL;
    size_t i = h - 0x3041u;
    return i < sizeof(kana_table) / sizeof(kana_table[0]) ? kana_table[i] : NULL;
}

static const char *kana_digraph(uint32_t h1, uint32_t h2)
{
    h1 = to_hira(h1);
    h2 = to_hira(h2);
    static const struct {
        uint16_t a, b;
        const char *rom;
    } di[] = {
        {0x304d, 0x3083, "kya"}, {0x304d, 0x3085, "kyu"}, {0x304d, 0x3087, "kyo"},
        {0x304e, 0x3083, "gya"}, {0x304e, 0x3085, "gyu"}, {0x304e, 0x3087, "gyo"},
        {0x3057, 0x3083, "sha"}, {0x3057, 0x3085, "shu"}, {0x3057, 0x3087, "sho"},
        {0x3058, 0x3083, "ja"},  {0x3058, 0x3085, "ju"},  {0x3058, 0x3087, "jo"},
        {0x3061, 0x3083, "cha"}, {0x3061, 0x3085, "chu"}, {0x3061, 0x3087, "cho"},
        {0x3062, 0x3083, "ja"},  {0x3062, 0x3085, "ju"},  {0x3062, 0x3087, "jo"},
        {0x306b, 0x3083, "nya"}, {0x306b, 0x3085, "nyu"}, {0x306b, 0x3087, "nyo"},
        {0x3072, 0x3083, "hya"}, {0x3072, 0x3085, "hyu"}, {0x3072, 0x3087, "hyo"},
        {0x3073, 0x3083, "bya"}, {0x3073, 0x3085, "byu"}, {0x3073, 0x3087, "byo"},
        {0x3074, 0x3083, "pya"}, {0x3074, 0x3085, "pyu"}, {0x3074, 0x3087, "pyo"},
        {0x307f, 0x3083, "mya"}, {0x307f, 0x3085, "myu"}, {0x307f, 0x3087, "myo"},
        {0x308a, 0x3083, "rya"}, {0x308a, 0x3085, "ryu"}, {0x308a, 0x3087, "ryo"},
        {0x3075, 0x3041, "fa"},  {0x3075, 0x3043, "fi"},  {0x3075, 0x3047, "fe"},
        {0x3075, 0x3049, "fo"},  {0x3075, 0x3085, "fyu"},
        {0x3066, 0x3043, "ti"},  {0x3067, 0x3043, "di"},  {0x3066, 0x3085, "tyu"},
        {0x3067, 0x3085, "dyu"}, {0x3068, 0x3045, "tu"},  {0x3069, 0x3045, "du"},
        {0x3046, 0x3043, "wi"},  {0x3046, 0x3047, "we"},  {0x3046, 0x3049, "wo"},
        {0x3094, 0x3041, "va"},  {0x3094, 0x3043, "vi"},  {0x3094, 0x3047, "ve"},
        {0x3094, 0x3049, "vo"},  {0x3094, 0x3085, "vyu"},
        {0x3057, 0x3047, "she"}, {0x3058, 0x3047, "je"},  {0x3061, 0x3047, "che"},
        {0x3064, 0x3041, "tsa"}, {0x3064, 0x3043, "tsi"}, {0x3064, 0x3047, "tse"},
        {0x3064, 0x3049, "tso"},
        {0x304f, 0x3041, "kwa"}, {0x304f, 0x3043, "kwi"}, {0x304f, 0x3047, "kwe"},
        {0x304f, 0x3049, "kwo"}, {0x3050, 0x3041, "gwa"},
        {0x3090, 0x3047, "we"},  {0x3046, 0x3041, "wa"},
    };
    for (size_t i = 0; i < sizeof(di) / sizeof(di[0]); ++i) {
        if (di[i].a == h1 && di[i].b == h2)
            return di[i].rom;
    }
    return NULL;
}

static const char *lookup_fallback(uint32_t cp)
{
    size_t lo = 0;
    size_t hi = sizeof(search_fb_entries) / sizeof(search_fb_entries[0]);
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2u;
        if (search_fb_entries[mid].cp < cp)
            lo = mid + 1u;
        else
            hi = mid;
    }
    if (lo < sizeof(search_fb_entries) / sizeof(search_fb_entries[0]) &&
        search_fb_entries[lo].cp == cp) {
        return (const char *)(search_fb_pool + search_fb_entries[lo].off);
    }
    return NULL;
}

typedef enum {
    UNIT_EN = 0,
    UNIT_KANA = 1,
    UNIT_CJK = 2,
} unit_kind_t;

typedef struct {
    unit_kind_t kind;
    char surface[24];
    char short_rom[16];
    char *reads;
} unit_t;

static bool list_contains(const char *csv, const char *cand)
{
    if (!csv || !csv[0])
        return false;
    size_t clen = strlen(cand);
    const char *p = csv;
    while (*p) {
        const char *comma = strchr(p, ',');
        size_t tok_len = comma ? (size_t)(comma - p) : strlen(p);
        if (tok_len == clen && memcmp(p, cand, clen) == 0)
            return true;
        if (!comma)
            break;
        p = comma + 1;
    }
    return false;
}

static void append_unique_pipe(sbuf_t *dst, const char *pipe_list)
{
    if (!pipe_list || !pipe_list[0])
        return;
    const char *p = pipe_list;
    size_t added = 0;
    while (*p && added < MAX_UNIT_READS) {
        const char *sep = strchr(p, '|');
        size_t len = sep ? (size_t)(sep - p) : strlen(p);
        if (len > 0 && len < 60) {
            char tmp[64];
            memcpy(tmp, p, len);
            tmp[len] = '\0';
            if (!list_contains(dst->buf, tmp)) {
                if (dst->len > 0)
                    sbuf_addc(dst, ',');
                sbuf_addn(dst, tmp, len);
                ++added;
            }
        }
        if (!sep)
            break;
        p = sep + 1;
    }
}

static void append_unique_one(sbuf_t *dst, const char *cand)
{
    if (!cand || !cand[0] || list_contains(dst->buf, cand))
        return;
    if (dst->len > 0)
        sbuf_addc(dst, ',');
    sbuf_adds(dst, cand);
}

static void append_kana_mora(sbuf_t *reads, const char *base, char sokuon_c, bool has_long)
{
    char cands[2][20];
    size_t ncands = 0;
    if (sokuon_c) {
        snprintf(cands[ncands++], 20, "%c%s", sokuon_c, base);
        if (strncmp(base, "ch", 2) == 0)
            snprintf(cands[ncands++], 20, "c%s", base);
    } else {
        snprintf(cands[ncands++], 20, "%s", base);
    }
    for (size_t i = 0; i < ncands; ++i) {
        append_unique_one(reads, cands[i]);
        if (has_long) {
            size_t l = strlen(cands[i]);
            if (l > 0 && strchr("aeiou", cands[i][l - 1])) {
                char prolonged[48];
                snprintf(prolonged, sizeof(prolonged), "%s%c", cands[i], cands[i][l - 1]);
                append_unique_one(reads, prolonged);
            }
        }
    }
}

char *sonix_search_compile(sonix_dicts_t *dicts, const char *text)
{
    if (!text || !text[0])
        return strdup("");

    size_t ucap = 32;
    size_t ucount = 0;
    unit_t *units = calloc(ucap, sizeof(*units));
    if (!units)
        return NULL;

    const unsigned char *p = (const unsigned char *)text;
    char dict_buf[640];

    while (*p) {
        const unsigned char *prev_p = p;
        uint32_t cp = utf8_next(&p);
        if (cp < 128 && isalnum((int)cp)) {
            char word[64];
            size_t wl = 0;
            word[wl++] = (char)tolower((int)cp);
            while (*p && *p < 128 && isalnum((int)*p)) {
                if (wl + 1 < sizeof(word))
                    word[wl++] = (char)tolower((int)*p);
                ++p;
            }
            word[wl] = '\0';
            sbuf_t reads = {0};
            char tagged[68];
            snprintf(tagged, sizeof(tagged), "$%s", word);
            sbuf_adds(&reads, tagged);
            if (dicts && dicts->en.fd >= 0 && wl >= 2 &&
                sonix_dict_lookup(&dicts->en, word, dict_buf, sizeof(dict_buf))) {
                append_unique_pipe(&reads, dict_buf);
            }
            if (ucount == ucap) {
                unit_t *nu = realloc(units, ucap * 2u * sizeof(*units));
                if (!nu) {
                    free(reads.buf);
                    goto fail;
                }
                units = nu;
                ucap *= 2u;
            }
            units[ucount].kind = UNIT_EN;
            units[ucount].surface[0] = '\0';
            units[ucount].reads = reads.buf;
            ++ucount;
            continue;
        }

        if (cp == 0x3063u || cp == 0x30c3u) {
            const unsigned char *look = p;
            uint32_t nxt1 = utf8_next(&look);
            if (nxt1 && is_kana_cp(nxt1) && nxt1 != 0x30fcu) {
                const unsigned char *after1 = look;
                uint32_t nxt2 = *look ? utf8_next(&look) : 0;
                const char *base = nxt2 ? kana_digraph(nxt1, nxt2) : NULL;
                const unsigned char *end_kana = base ? look : after1;
                if (!base)
                    base = kana_base_romaji(nxt1);
                const unsigned char *after_base = end_kana;
                bool has_long = false;
                if (*end_kana && utf8_next(&end_kana) == 0x30fcu)
                    has_long = true;
                else
                    end_kana = after_base;
                if (base && base[0]) {
                    sbuf_t reads = {0};
                    char sokuon_c = strncmp(base, "ch", 2) == 0 ? 't' : base[0];
                    append_kana_mora(&reads, base, sokuon_c, has_long);
                    if (ucount == ucap) {
                        unit_t *nu = realloc(units, ucap * 2u * sizeof(*units));
                        if (!nu) {
                            free(reads.buf);
                            goto fail;
                        }
                        units = nu;
                        ucap *= 2u;
                    }
                    size_t slen = (size_t)(end_kana - prev_p);
                    if (slen >= sizeof(units[ucount].surface))
                        slen = sizeof(units[ucount].surface) - 1u;
                    memcpy(units[ucount].surface, prev_p, slen);
                    units[ucount].surface[slen] = '\0';
                    snprintf(units[ucount].short_rom, sizeof(units[ucount].short_rom),
                             "%c%s", sokuon_c, base);
                    units[ucount].kind = UNIT_KANA;
                    units[ucount].reads = reads.buf;
                    ++ucount;
                    p = end_kana;
                    continue;
                }
            }
            continue;
        }

        if (cp == 0x30fcu)
            continue;

        if (is_kana_cp(cp)) {
            const unsigned char *look = p;
            uint32_t nxt = *look ? utf8_next(&look) : 0;
            const char *base = nxt ? kana_digraph(cp, nxt) : NULL;
            const unsigned char *end_kana = base ? look : p;
            if (!base)
                base = kana_base_romaji(cp);
            const unsigned char *after_base = end_kana;
            bool has_long = false;
            if (*end_kana && utf8_next(&end_kana) == 0x30fcu)
                has_long = true;
            else
                end_kana = after_base;
            if (base && base[0]) {
                sbuf_t reads = {0};
                append_kana_mora(&reads, base, 0, has_long);
                if (ucount == ucap) {
                    unit_t *nu = realloc(units, ucap * 2u * sizeof(*units));
                    if (!nu) {
                        free(reads.buf);
                        goto fail;
                    }
                    units = nu;
                    ucap *= 2u;
                }
                size_t slen = (size_t)(end_kana - prev_p);
                if (slen >= sizeof(units[ucount].surface))
                    slen = sizeof(units[ucount].surface) - 1u;
                memcpy(units[ucount].surface, prev_p, slen);
                units[ucount].surface[slen] = '\0';
                snprintf(units[ucount].short_rom, sizeof(units[ucount].short_rom), "%s", base);
                units[ucount].kind = UNIT_KANA;
                units[ucount].reads = reads.buf;
                ++ucount;
                p = end_kana;
            }
            continue;
        }

        if (is_cjk_cp(cp)) {
            char u8[5];
            cp_to_utf8(cp, u8);
            sbuf_t reads = {0};
            const char *fb = lookup_fallback(cp);
            if (fb)
                append_unique_pipe(&reads, fb);
            if (!reads.len && dicts) {
                if (dicts->jp.fd >= 0 &&
                    sonix_dict_lookup(&dicts->jp, u8, dict_buf, sizeof(dict_buf))) {
                    append_unique_pipe(&reads, dict_buf);
                }
                if (dicts->zh.fd >= 0 &&
                    sonix_dict_lookup(&dicts->zh, u8, dict_buf, sizeof(dict_buf))) {
                    append_unique_pipe(&reads, dict_buf);
                }
            }
            if (reads.len > 0) {
                if (ucount == ucap) {
                    unit_t *nu = realloc(units, ucap * 2u * sizeof(*units));
                    if (!nu) {
                        free(reads.buf);
                        goto fail;
                    }
                    units = nu;
                    ucap *= 2u;
                }
                units[ucount].kind = UNIT_CJK;
                snprintf(units[ucount].surface, sizeof(units[ucount].surface), "%s", u8);
                units[ucount].reads = reads.buf;
                ++ucount;
            } else {
                free(reads.buf);
            }
        }
    }

    sbuf_t out = {0};
    for (size_t u = 0; u < ucount; ++u) {
        sbuf_adds(&out, units[u].reads);

        if (units[u].kind == UNIT_CJK || units[u].kind == UNIT_KANA) {
            char surf[128];
            size_t slen = strlen(units[u].surface);
            if (slen < sizeof(surf))
                memcpy(surf, units[u].surface, slen + 1u);
            bool has_cjk = (units[u].kind == UNIT_CJK);
            for (size_t span = 2; span <= MAX_SPAN && u + span <= ucount; ++span) {
                unit_t *nxt = &units[u + span - 1u];
                if (nxt->kind != UNIT_CJK && nxt->kind != UNIT_KANA)
                    break;
                if (nxt->kind == UNIT_CJK)
                    has_cjk = true;
                size_t add_len = strlen(nxt->surface);
                if (slen + add_len >= sizeof(surf))
                    break;
                memcpy(surf + slen, nxt->surface, add_len + 1u);
                slen += add_len;
                if (!has_cjk || !dicts)
                    continue;
                sbuf_t span_reads = {0};
                if (dicts->jp.fd >= 0 &&
                    sonix_dict_lookup(&dicts->jp, surf, dict_buf, sizeof(dict_buf))) {
                    append_unique_pipe(&span_reads, dict_buf);
                }
                if (dicts->zh.fd >= 0 &&
                    sonix_dict_lookup(&dicts->zh, surf, dict_buf, sizeof(dict_buf))) {
                    append_unique_pipe(&span_reads, dict_buf);
                }
                if (span_reads.len > 0) {
                    char pfx[16];
                    snprintf(pfx, sizeof(pfx), ";@%zu:", span);
                    sbuf_adds(&out, pfx);
                    sbuf_adds(&out, span_reads.buf);
                }
                free(span_reads.buf);
            }
        }

        if (units[u].kind == UNIT_KANA && dicts && dicts->en.fd >= 0) {
            char krom[128];
            krom[0] = '~';
            size_t klen = strlen(units[u].short_rom);
            if (1u + klen < sizeof(krom))
                memcpy(krom + 1u, units[u].short_rom, klen + 1u);
            size_t rlen = 1u + klen;
            for (size_t span = 2; span <= MAX_SPAN && u + span <= ucount; ++span) {
                unit_t *nxt = &units[u + span - 1u];
                if (nxt->kind != UNIT_KANA)
                    break;
                size_t add_len = strlen(nxt->short_rom);
                if (rlen + add_len >= sizeof(krom))
                    break;
                memcpy(krom + rlen, nxt->short_rom, add_len + 1u);
                rlen += add_len;
                if (rlen - 1u >= 4u &&
                    sonix_dict_lookup(&dicts->en, krom, dict_buf, sizeof(dict_buf))) {
                    sbuf_t en_reads = {0};
                    append_unique_pipe(&en_reads, dict_buf);
                    if (en_reads.len > 0) {
                        char pfx[16];
                        snprintf(pfx, sizeof(pfx), ";@%zu:", span);
                        sbuf_adds(&out, pfx);
                        sbuf_adds(&out, en_reads.buf);
                    }
                    free(en_reads.buf);
                }
            }
        }

        sbuf_addc(&out, '|');
    }

    for (size_t u = 0; u < ucount; ++u)
        free(units[u].reads);
    free(units);
    return out.buf ? out.buf : strdup("");

fail:
    for (size_t u = 0; u < ucount; ++u)
        free(units[u].reads);
    free(units);
    return NULL;
}

char *sonix_search_key(const char *text)
{
    return sonix_search_compile(NULL, text);
}

static unsigned ctz64(uint64_t x)
{
#if defined(__GNUC__) || defined(__clang__)
    return (unsigned)__builtin_ctzll(x);
#else
    unsigned n = 0;
    while ((x & 1ULL) == 0ULL) {
        x >>= 1;
        ++n;
    }
    return n;
#endif
}

int sonix_search_score(const char *compiled, const char *query)
{
    if (!query || !query[0])
        return 3;
    if (!compiled || !compiled[0])
        return 0;

    char q[48];
    size_t M = 0;
    while (query[M] && M + 1u < sizeof(q)) {
        q[M] = (char)tolower((unsigned char)query[M]);
        ++M;
    }
    q[M] = '\0';
    if (M == 0)
        return 3;

    uint64_t dp[RING_SZ] = {0};
    uint64_t init_dp[RING_SZ] = {0};
    int best = 0;
    size_t pos = 0;
    const char *p = compiled;

    while (*p) {
        const char *unit_end = strchr(p, '|');
        size_t ulen = unit_end ? (size_t)(unit_end - p) : strlen(p);
        uint64_t active = dp[pos & (RING_SZ - 1u)] | 1ULL;
        uint64_t init_active = init_dp[pos & (RING_SZ - 1u)] | 1ULL;
        dp[pos & (RING_SZ - 1u)] = 0;
        init_dp[pos & (RING_SZ - 1u)] = 0;

        const char *ep = p;
        const char *u_stop = p + ulen;
        while (ep < u_stop) {
            const char *semi = memchr(ep, ';', (size_t)(u_stop - ep));
            const char *e_stop = semi ? semi : u_stop;
            size_t span = 1;
            const char *rp = ep;
            if (rp < e_stop && *rp == '@') {
                ++rp;
                span = 0;
                while (rp < e_stop && *rp >= '0' && *rp <= '9') {
                    span = span * 10u + (size_t)(*rp - '0');
                    ++rp;
                }
                if (rp < e_stop && *rp == ':')
                    ++rp;
                if (span == 0 || span >= RING_SZ)
                    span = 1;
            }
            size_t dst = (pos + span) & (RING_SZ - 1u);

            while (rp < e_stop) {
                const char *comma = memchr(rp, ',', (size_t)(e_stop - rp));
                const char *c_stop = comma ? comma : e_stop;
                bool is_ascii = (rp < c_stop && *rp == '$');
                if (is_ascii)
                    ++rp;

                char clean[96];
                char inits[16];
                size_t clen = 0;
                size_t ilen = 0;
                bool want_init = true;
                for (const char *c = rp; c < c_stop; ++c) {
                    if (*c == '\'') {
                        want_init = true;
                        continue;
                    }
                    if (want_init && ilen + 1u < sizeof(inits)) {
                        inits[ilen++] = *c;
                        want_init = false;
                    }
                    if (clen + 1u < sizeof(clean))
                        clean[clen++] = *c;
                }
                clean[clen] = '\0';
                inits[ilen] = '\0';

                if (clen > 0) {
                    if (is_ascii && strstr(clean, q) != NULL) {
                        if (strncmp(clean, q, M) == 0)
                            return 3;
                        if (best < 2)
                            best = 2;
                    }

                    uint64_t tmp = active;
                    while (tmp) {
                        unsigned k = ctz64(tmp);
                        tmp &= tmp - 1ULL;
                        size_t rem = M - k;
                        if (clen >= rem) {
                            if (memcmp(clean, q + k, rem) == 0)
                                return 3;
                        } else if (memcmp(clean, q + k, clen) == 0) {
                            dp[dst] |= 1ULL << (k + clen);
                        }
                    }

                    if (span == 1 && ilen > 0 && best < 1) {
                        uint64_t itmp = init_active;
                        while (itmp) {
                            unsigned k = ctz64(itmp);
                            itmp &= itmp - 1ULL;
                            size_t rem = M - k;
                            if (ilen >= rem) {
                                if (memcmp(inits, q + k, rem) == 0) {
                                    best = 1;
                                    break;
                                }
                            } else if (memcmp(inits, q + k, ilen) == 0) {
                                init_dp[dst] |= 1ULL << (k + ilen);
                            }
                        }
                    }
                }
                rp = comma ? comma + 1 : e_stop;
            }
            ep = semi ? semi + 1 : u_stop;
        }
        ++pos;
        if (!unit_end)
            break;
        p = unit_end + 1;
    }
    return best;
}

int sonix_search_match(const char *compiled, const char *query)
{
    return sonix_search_score(compiled, query) > 0;
}
