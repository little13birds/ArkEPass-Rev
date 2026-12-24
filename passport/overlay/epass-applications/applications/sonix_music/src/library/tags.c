#define _POSIX_C_SOURCE 200809L
#define _FILE_OFFSET_BITS 64
#include "tags.h"
#include "epass_cue.h"
#include "text_conv.h"

#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

enum {
    MAX_ID3_TAG_BYTES = 512u * 1024u,
    MAX_VORBIS_BLOCK_BYTES = 256u * 1024u,
    MAX_WAV_INFO_BYTES = 128u * 1024u,
};

static const char *const id3v1_genres[] = {
    "Blues", "Classic Rock", "Country", "Dance", "Disco", "Funk", "Grunge",
    "Hip-Hop", "Jazz", "Metal", "New Age", "Oldies", "Other", "Pop", "R&B",
    "Rap", "Reggae", "Rock", "Techno", "Industrial", "Alternative", "Ska",
    "Death Metal", "Pranks", "Soundtrack", "Euro-Techno", "Ambient",
    "Trip-Hop", "Vocal", "Jazz+Funk", "Fusion", "Trance", "Classical",
    "Instrumental", "Acid", "House", "Game", "Sound Clip", "Gospel", "Noise",
    "AlternRock", "Bass", "Soul", "Punk", "Space", "Meditative",
    "Instrumental Pop", "Instrumental Rock", "Ethnic", "Gothic", "Darkwave",
    "Techno-Industrial", "Electronic", "Pop-Folk", "Eurodance", "Dream",
    "Southern Rock", "Comedy", "Cult", "Gangsta", "Top 40", "Christian Rap",
    "Pop/Funk", "Jungle", "Native American", "Cabaret", "New Wave",
    "Psychedelic", "Rave", "Showtunes", "Trailer", "Lo-Fi", "Tribal",
    "Acid Punk", "Acid Jazz", "Polka", "Retro", "Musical", "Rock & Roll",
    "Hard Rock", "Folk", "Folk-Rock", "National Folk", "Swing", "Fast Fusion",
    "Bebop", "Latin", "Revival", "Celtic", "Bluegrass", "Avantgarde",
    "Gothic Rock", "Progressive Rock", "Psychedelic Rock", "Symphonic Rock",
    "Slow Rock", "Big Band", "Chorus", "Easy Listening", "Acoustic", "Humour",
    "Speech", "Chanson", "Opera", "Chamber Music", "Sonata", "Symphony",
    "Booty Bass", "Primus", "Porn Groove", "Satire", "Slow Jam", "Club", "Tango",
    "Samba", "Folklore", "Ballad", "Power Ballad", "Rhythmic Soul", "Freestyle",
    "Duet", "Punk Rock", "Drum Solo", "A Cappella", "Euro-House", "Dance Hall",
    "Goa", "Drum & Bass", "Club-House", "Hardcore", "Terror", "Indie", "BritPop",
    "Negerpunk", "Polsk Punk", "Beat", "Christian Gangsta Rap", "Heavy Metal",
    "Black Metal", "Crossover", "Contemporary Christian", "Christian Rock",
    "Merengue", "Salsa", "Thrash Metal", "Anime", "JPop", "Synthpop", "Abstract",
    "Art Rock", "Baroque", "Bhangra", "Big Beat", "Breakbeat", "Chillout",
    "Downtempo", "Dub", "EBM", "Eclectic", "Electro", "Electroclash", "Emo",
    "Experimental", "Garage", "Global", "IDM", "Illbient", "Industro-Goth",
    "Jam Band", "Krautrock", "Leftfield", "Lounge", "Math Rock", "New Romantic",
    "Nu-Breakz", "Post-Punk", "Post-Rock", "Psytrance", "Shoegaze", "Space Rock",
    "Trop Rock", "World Music", "Neoclassical", "Audiobook", "Audio Theatre",
    "Neue Deutsche Welle", "Podcast", "Indie Rock", "G-Funk", "Dubstep",
    "Garage Rock", "Psybient",
};

static uint32_t be24(const uint8_t *p)
{
    return ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2];
}

static uint32_t be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | p[3];
}

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint32_t syncsafe32(const uint8_t *p)
{
    return ((uint32_t)(p[0] & 0x7fu) << 21) | ((uint32_t)(p[1] & 0x7fu) << 14) |
           ((uint32_t)(p[2] & 0x7fu) << 7) | (uint32_t)(p[3] & 0x7fu);
}

static void trim_inplace(char *s)
{
    size_t len = strlen(s);
    while (len > 0 && ((unsigned char)s[len - 1] <= ' '))
        s[--len] = '\0';
    size_t start = 0;
    while (s[start] && (unsigned char)s[start] <= ' ')
        ++start;
    if (start > 0)
        memmove(s, s + start, len - start + 1);
}

static void append_utf8_cp(char *dst, size_t dst_cap, size_t *pos, uint32_t cp)
{
    if (cp == 0)
        return;
    if (cp < 0x80u) {
        if (*pos + 1 < dst_cap)
            dst[(*pos)++] = (char)cp;
    } else if (cp < 0x800u) {
        if (*pos + 2 < dst_cap) {
            dst[(*pos)++] = (char)(0xc0u | (cp >> 6));
            dst[(*pos)++] = (char)(0x80u | (cp & 0x3fu));
        }
    } else if (cp < 0x10000u) {
        if (*pos + 3 < dst_cap) {
            dst[(*pos)++] = (char)(0xe0u | (cp >> 12));
            dst[(*pos)++] = (char)(0x80u | ((cp >> 6) & 0x3fu));
            dst[(*pos)++] = (char)(0x80u | (cp & 0x3fu));
        }
    } else if (cp <= 0x10ffffu) {
        if (*pos + 4 < dst_cap) {
            dst[(*pos)++] = (char)(0xf0u | (cp >> 18));
            dst[(*pos)++] = (char)(0x80u | ((cp >> 12) & 0x3fu));
            dst[(*pos)++] = (char)(0x80u | ((cp >> 6) & 0x3fu));
            dst[(*pos)++] = (char)(0x80u | (cp & 0x3fu));
        }
    }
}

static void decode_text(uint8_t encoding, const uint8_t *src, size_t len,
                        char *dst, size_t dst_cap)
{
    if (!dst || dst_cap == 0)
        return;
    dst[0] = '\0';
    if (!src || len == 0)
        return;

    size_t pos = 0;
    if (encoding == 3) { /* UTF-8 */
        for (size_t i = 0; i < len && pos + 1 < dst_cap; ++i) {
            if (src[i] == 0)
                break;
            dst[pos++] = (char)src[i];
        }
        dst[pos] = '\0';
        trim_inplace(dst);
        return;
    }
    if (encoding == 0) { /* ISO-8859-1 (or legacy GBK/SJIS/UTF-8 in ID3v2) */
        size_t actual_len = 0;
        while (actual_len < len && src[actual_len] != 0)
            ++actual_len;
        char *conv = sonix_text_to_utf8(src, actual_len, false);
        if (conv) {
            snprintf(dst, dst_cap, "%s", conv);
            free(conv);
        }
        trim_inplace(dst);
        return;
    }
    if (encoding == 1 || encoding == 2) { /* UTF-16 */
        bool big_endian = (encoding == 2);
        size_t i = 0;
        if (encoding == 1 && len >= 2) {
            if (src[0] == 0xff && src[1] == 0xfe) {
                big_endian = false;
                i = 2;
            } else if (src[0] == 0xfe && src[1] == 0xff) {
                big_endian = true;
                i = 2;
            } else {
                big_endian = false;
            }
        }
        while (i + 1 < len) {
            uint16_t w = big_endian
                             ? (uint16_t)(((uint16_t)src[i] << 8) | src[i + 1])
                             : (uint16_t)(((uint16_t)src[i + 1] << 8) | src[i]);
            i += 2;
            if (w == 0)
                break;
            uint32_t cp = w;
            if (w >= 0xd800u && w <= 0xdbffu && i + 1 < len) {
                uint16_t w2 = big_endian
                                  ? (uint16_t)(((uint16_t)src[i] << 8) | src[i + 1])
                                  : (uint16_t)(((uint16_t)src[i + 1] << 8) | src[i]);
                if (w2 >= 0xdc00u && w2 <= 0xdfffu) {
                    cp = 0x10000u + (((uint32_t)(w - 0xd800u) << 10) | (uint32_t)(w2 - 0xdc00u));
                    i += 2;
                }
            }
            append_utf8_cp(dst, dst_cap, &pos, cp);
        }
        dst[pos] = '\0';
        trim_inplace(dst);
    }
}

static size_t undo_unsync(uint8_t *buf, size_t len)
{
    size_t w = 0;
    for (size_t r = 0; r < len; ++r) {
        buf[w++] = buf[r];
        if (buf[r] == 0xff && r + 1 < len && buf[r + 1] == 0x00)
            ++r;
    }
    return w;
}

static void set_if_empty(char *dst, size_t dst_cap, const char *val)
{
    if (!dst[0] && val && val[0]) {
        size_t len = strlen(val);
        if (len >= dst_cap)
            len = dst_cap - 1;
        memcpy(dst, val, len);
        dst[len] = '\0';
        trim_inplace(dst);
    }
}

static void apply_genre(char *dst, size_t dst_cap, const char *raw)
{
    if (!raw || !raw[0] || dst[0])
        return;
    const char *p = raw;
    if (p[0] == '(') {
        char *end = NULL;
        long idx = strtol(p + 1, &end, 10);
        if (end && *end == ')' && idx >= 0 &&
            (size_t)idx < sizeof(id3v1_genres) / sizeof(id3v1_genres[0])) {
            set_if_empty(dst, dst_cap, end[1] ? end + 1 : id3v1_genres[idx]);
            return;
        }
    }
    bool all_digits = true;
    for (size_t i = 0; p[i]; ++i) {
        if (!isdigit((unsigned char)p[i])) {
            all_digits = false;
            break;
        }
    }
    if (all_digits) {
        long idx = strtol(p, NULL, 10);
        if (idx >= 0 && (size_t)idx < sizeof(id3v1_genres) / sizeof(id3v1_genres[0])) {
            set_if_empty(dst, dst_cap, id3v1_genres[idx]);
            return;
        }
    }
    set_if_empty(dst, dst_cap, raw);
}

static int parse_leading_int(const char *s)
{
    if (!s || !s[0])
        return 0;
    long v = strtol(s, NULL, 10);
    return v > 0 && v <= 99999 ? (int)v : 0;
}

static void apply_id3_frame(sonix_tags_t *out, const char *id, const char *val)
{
    if (!val || !val[0])
        return;
    if (!strcmp(id, "TIT2") || !strcmp(id, "TT2")) {
        set_if_empty(out->title, sizeof(out->title), val);
        out->has_tags = true;
    } else if (!strcmp(id, "TPE1") || !strcmp(id, "TP1")) {
        set_if_empty(out->artist, sizeof(out->artist), val);
        out->has_tags = true;
    } else if (!strcmp(id, "TALB") || !strcmp(id, "TAL")) {
        set_if_empty(out->album, sizeof(out->album), val);
        out->has_tags = true;
    } else if (!strcmp(id, "TPE2") || !strcmp(id, "TP2")) {
        set_if_empty(out->album_artist, sizeof(out->album_artist), val);
        out->has_tags = true;
    } else if (!strcmp(id, "TCON") || !strcmp(id, "TCO")) {
        apply_genre(out->genre, sizeof(out->genre), val);
        out->has_tags = true;
    } else if (!strcmp(id, "TYER") || !strcmp(id, "TDRC") || !strcmp(id, "TYE")) {
        if (!out->year) {
            int y = parse_leading_int(val);
            if (y >= 1000 && y <= 2999) {
                out->year = y;
                out->has_tags = true;
            }
        }
    } else if (!strcmp(id, "TRCK") || !strcmp(id, "TRK")) {
        if (!out->track_number) {
            int n = parse_leading_int(val);
            if (n > 0) {
                out->track_number = n;
                out->has_tags = true;
            }
        }
    } else if (!strcmp(id, "TPOS") || !strcmp(id, "TPA")) {
        if (!out->disc_number) {
            int n = parse_leading_int(val);
            if (n > 0) {
                out->disc_number = n;
                out->has_tags = true;
            }
        }
    }
}

static void parse_id3v2_fp(FILE *fp, off_t base_offset, sonix_tags_t *out, char **lyrics_out)
{
    uint8_t hdr[10];
    if (fseeko(fp, base_offset, SEEK_SET) != 0 || fread(hdr, 1, 10, fp) != 10)
        return;
    if (memcmp(hdr, "ID3", 3) != 0)
        return;
    uint8_t ver = hdr[3];
    if (ver < 2 || ver > 4)
        return;
    uint8_t flags = hdr[5];
    uint32_t tag_size = syncsafe32(hdr + 6);
    if (tag_size == 0)
        return;
    size_t read_size = tag_size > MAX_ID3_TAG_BYTES ? MAX_ID3_TAG_BYTES : tag_size;
    uint8_t *buf = malloc(read_size);
    if (!buf)
        return;
    size_t got = fread(buf, 1, read_size, fp);
    size_t pos = 0;

    if (ver != 4 && (flags & 0x80u))
        got = undo_unsync(buf, got);
    if ((ver == 3 || ver == 4) && (flags & 0x40u) && pos + 4 <= got) {
        uint32_t ext = (ver == 4) ? syncsafe32(buf + pos) : (be32(buf + pos) + 4u);
        if (ext <= got - pos)
            pos += ext;
    }

    while (pos < got) {
        if (buf[pos] == 0)
            break;
        char id[5] = {0};
        uint32_t fsize = 0;
        uint16_t fflags = 0;
        size_t hdr_len = (ver == 2) ? 6u : 10u;
        if (pos + hdr_len > got)
            break;
        if (ver == 2) {
            memcpy(id, buf + pos, 3);
            fsize = be24(buf + pos + 3);
        } else {
            memcpy(id, buf + pos, 4);
            fsize = (ver == 4) ? syncsafe32(buf + pos + 4) : be32(buf + pos + 4);
            fflags = (uint16_t)(((uint16_t)buf[pos + 8] << 8) | buf[pos + 9]);
        }
        pos += hdr_len;
        if (fsize == 0 || fsize > got - pos)
            break;

        bool text_frame = (id[0] == 'T' && strcmp(id, "TXXX") != 0 && strcmp(id, "TXX") != 0);
        bool uslt_frame = (lyrics_out && !*lyrics_out &&
                           (!strcmp(id, "USLT") || !strcmp(id, "ULT")));
        if (text_frame || !strcmp(id, "TXXX") || uslt_frame) {
            uint8_t *fdata = malloc(fsize);
            if (fdata) {
                memcpy(fdata, buf + pos, fsize);
                size_t flen = fsize;
                size_t off = 0;
                if (ver == 4 && (fflags & 0x0002u))
                    flen = undo_unsync(fdata, flen);
                if (ver == 4 && (fflags & 0x0001u) && flen >= 4)
                    off = 4;
                if (off < flen) {
                    if (uslt_frame) {
                        /* USLT/ULT: 1 byte encoding, 3 byte language, NUL-terminated descriptor, lyrics */
                        if (off + 4 < flen) {
                            uint8_t enc = fdata[off];
                            size_t sep = off + 4;
                            if (enc == 1 || enc == 2) {
                                while (sep + 1 < flen && (fdata[sep] != 0 || fdata[sep + 1] != 0))
                                    sep += 2;
                                sep += 2;
                            } else {
                                while (sep < flen && fdata[sep] != 0)
                                    ++sep;
                                sep += 1;
                            }
                            if (sep < flen) {
                                size_t cap = (flen - sep) * 3u + 4u;
                                if (cap > 262144u)
                                    cap = 262144u;
                                char *lbuf = malloc(cap);
                                if (lbuf) {
                                    decode_text(enc, fdata + sep, flen - sep, lbuf, cap);
                                    if (lbuf[0])
                                        *lyrics_out = lbuf;
                                    else
                                        free(lbuf);
                                }
                            }
                        }
                    } else if (!strcmp(id, "TXXX")) {
                        uint8_t enc = fdata[off];
                        size_t sep = off + 1;
                        if (enc == 1 || enc == 2) {
                            while (sep + 1 < flen && (fdata[sep] != 0 || fdata[sep + 1] != 0))
                                sep += 2;
                            if (sep + 1 < flen) {
                                char desc[64], val[64];
                                decode_text(enc, fdata + off + 1, sep - (off + 1), desc, sizeof(desc));
                                decode_text(enc, fdata + sep + 2, flen - (sep + 2), val, sizeof(val));
                                if (!strcasecmp(desc, "REPLAYGAIN_TRACK_GAIN")) {
                                    out->rg_gain_db = strtof(val, NULL);
                                    out->has_rg = true;
                                } else if (!strcasecmp(desc, "REPLAYGAIN_TRACK_PEAK")) {
                                    out->rg_peak = strtof(val, NULL);
                                }
                            }
                        } else {
                            while (sep < flen && fdata[sep] != 0)
                                ++sep;
                            if (sep < flen) {
                                char desc[64], val[64];
                                decode_text(enc, fdata + off + 1, sep - (off + 1), desc, sizeof(desc));
                                decode_text(enc, fdata + sep + 1, flen - (sep + 1), val, sizeof(val));
                                if (!strcasecmp(desc, "REPLAYGAIN_TRACK_GAIN")) {
                                    out->rg_gain_db = strtof(val, NULL);
                                    out->has_rg = true;
                                } else if (!strcasecmp(desc, "REPLAYGAIN_TRACK_PEAK")) {
                                    out->rg_peak = strtof(val, NULL);
                                }
                            }
                        }
                    } else {
                        char text[192];
                        decode_text(fdata[off], fdata + off + 1, flen - off - 1,
                                    text, sizeof(text));
                        apply_id3_frame(out, id, text);
                    }
                }
                free(fdata);
            }
        }
        pos += fsize;
    }
    free(buf);
}

static void parse_id3v1_fp(FILE *fp, sonix_tags_t *out)
{
    if (fseeko(fp, 0, SEEK_END) != 0)
        return;
    off_t size = ftello(fp);
    if (size < 128 || fseeko(fp, size - 128, SEEK_SET) != 0)
        return;
    uint8_t tail[128];
    if (fread(tail, 1, sizeof(tail), fp) != sizeof(tail) || memcmp(tail, "TAG", 3) != 0)
        return;

    char tmp[64];
    if (!out->title[0]) {
        decode_text(0, tail + 3, 30, tmp, sizeof(tmp));
        set_if_empty(out->title, sizeof(out->title), tmp);
    }
    if (!out->artist[0]) {
        decode_text(0, tail + 33, 30, tmp, sizeof(tmp));
        set_if_empty(out->artist, sizeof(out->artist), tmp);
    }
    if (!out->album[0]) {
        decode_text(0, tail + 63, 30, tmp, sizeof(tmp));
        set_if_empty(out->album, sizeof(out->album), tmp);
    }
    if (!out->year) {
        char ystr[8] = {0};
        memcpy(ystr, tail + 93, 4);
        int y = parse_leading_int(ystr);
        if (y >= 1000 && y <= 2999)
            out->year = y;
    }
    if (!out->track_number && tail[125] == 0 && tail[126] != 0)
        out->track_number = tail[126];
    if (!out->genre[0] && tail[127] < sizeof(id3v1_genres) / sizeof(id3v1_genres[0]))
        snprintf(out->genre, sizeof(out->genre), "%s", id3v1_genres[tail[127]]);
    if (out->title[0] || out->artist[0] || out->album[0] || out->genre[0] || out->year)
        out->has_tags = true;
}

static void apply_vorbis_kv(sonix_tags_t *out, const char *key, const char *val)
{
    if (!val || !val[0])
        return;
    if (!strcasecmp(key, "TITLE")) {
        set_if_empty(out->title, sizeof(out->title), val);
        out->has_tags = true;
    } else if (!strcasecmp(key, "ARTIST")) {
        set_if_empty(out->artist, sizeof(out->artist), val);
        out->has_tags = true;
    } else if (!strcasecmp(key, "ALBUM")) {
        set_if_empty(out->album, sizeof(out->album), val);
        out->has_tags = true;
    } else if (!strcasecmp(key, "ALBUMARTIST") || !strcasecmp(key, "ALBUM ARTIST")) {
        set_if_empty(out->album_artist, sizeof(out->album_artist), val);
        out->has_tags = true;
    } else if (!strcasecmp(key, "GENRE")) {
        set_if_empty(out->genre, sizeof(out->genre), val);
        out->has_tags = true;
    } else if (!strcasecmp(key, "DATE") || !strcasecmp(key, "YEAR")) {
        if (!out->year) {
            int y = parse_leading_int(val);
            if (y >= 1000 && y <= 2999) {
                out->year = y;
                out->has_tags = true;
            }
        }
    } else if (!strcasecmp(key, "TRACKNUMBER")) {
        if (!out->track_number) {
            int n = parse_leading_int(val);
            if (n > 0) {
                out->track_number = n;
                out->has_tags = true;
            }
        }
    } else if (!strcasecmp(key, "DISCNUMBER")) {
        if (!out->disc_number) {
            int n = parse_leading_int(val);
            if (n > 0) {
                out->disc_number = n;
                out->has_tags = true;
            }
        }
    } else if (!strcasecmp(key, "REPLAYGAIN_TRACK_GAIN")) {
        out->rg_gain_db = strtof(val, NULL);
        out->has_rg = true;
    } else if (!strcasecmp(key, "REPLAYGAIN_TRACK_PEAK")) {
        out->rg_peak = strtof(val, NULL);
    }
}

static void parse_vorbis_comment_block(const uint8_t *blk, size_t blen,
                                       sonix_tags_t *out, char **lyrics_out)
{
    if (blen < 8)
        return;
    size_t p = 0;
    uint32_t vlen = le32(blk + p);
    p += 4;
    if (vlen > blen - p)
        return;
    p += vlen;
    if (p + 4 > blen)
        return;
    uint32_t count = le32(blk + p);
    p += 4;
    for (uint32_t i = 0; i < count && p + 4 <= blen; ++i) {
        uint32_t clen = le32(blk + p);
        p += 4;
        if (clen > blen - p)
            break;
        char *entry = malloc(clen + 1);
        if (entry) {
            memcpy(entry, blk + p, clen);
            entry[clen] = '\0';
            char *eq = strchr(entry, '=');
            if (eq) {
                *eq = '\0';
                trim_inplace(eq + 1);
                if (lyrics_out && !*lyrics_out &&
                    (!strcasecmp(entry, "LYRICS") || !strcasecmp(entry, "UNSYNCEDLYRICS"))) {
                    if (eq[1])
                        *lyrics_out = strdup(eq + 1);
                }
                apply_vorbis_kv(out, entry, eq + 1);
            }
            free(entry);
        }
        p += clen;
    }
}

static void parse_flac_fp(FILE *fp, sonix_tags_t *out, char **lyrics_out)
{
    uint8_t magic[4];
    if (fseeko(fp, 0, SEEK_SET) != 0 || fread(magic, 1, 4, fp) != 4 ||
        memcmp(magic, "fLaC", 4) != 0)
        return;

    for (;;) {
        uint8_t bh[4];
        if (fread(bh, 1, 4, fp) != 4)
            break;
        bool last = (bh[0] & 0x80u) != 0;
        uint8_t btype = bh[0] & 0x7fu;
        uint32_t blen = be24(bh + 1);
        if (btype == 4 && blen >= 8 && blen <= MAX_VORBIS_BLOCK_BYTES) {
            uint8_t *blk = malloc(blen);
            if (!blk)
                break;
            if (fread(blk, 1, blen, fp) == blen)
                parse_vorbis_comment_block(blk, blen, out, lyrics_out);
            free(blk);
            break;
        }
        if (fseeko(fp, (off_t)blen, SEEK_CUR) != 0 || last)
            break;
    }
}

static void parse_ogg_fp(FILE *fp, sonix_tags_t *out, char **lyrics_out)
{
    uint8_t buf[65536];
    if (fseeko(fp, 0, SEEK_SET) != 0)
        return;
    size_t len = fread(buf, 1, sizeof(buf), fp);
    if (len < 32 || memcmp(buf, "OggS", 4) != 0)
        return;
    static const uint8_t pat[7] = {0x03, 'v', 'o', 'r', 'b', 'i', 's'};
    for (size_t i = 0; i + 16 < len; ++i) {
        if (!memcmp(buf + i, pat, sizeof(pat))) {
            parse_vorbis_comment_block(buf + i + sizeof(pat), len - i - sizeof(pat),
                                       out, lyrics_out);
            break;
        }
    }
}

static void parse_wav_fp(FILE *fp, sonix_tags_t *out, char **lyrics_out)
{
    uint8_t riff[12];
    if (fseeko(fp, 0, SEEK_SET) != 0 || fread(riff, 1, 12, fp) != 12)
        return;
    if (memcmp(riff, "RIFF", 4) != 0 || memcmp(riff + 8, "WAVE", 4) != 0)
        return;

    off_t pos = 12;
    for (;;) {
        uint8_t ch[8];
        if (fseeko(fp, pos, SEEK_SET) != 0 || fread(ch, 1, 8, fp) != 8)
            break;
        uint32_t size = le32(ch + 4);
        off_t data_pos = pos + 8;
        if (!memcmp(ch, "LIST", 4) && size >= 4 && size <= MAX_WAV_INFO_BYTES) {
            uint8_t *blk = malloc(size);
            if (blk && fread(blk, 1, size, fp) == size && !memcmp(blk, "INFO", 4)) {
                size_t p = 4;
                while (p + 8 <= size) {
                    uint32_t sub = le32(blk + p + 4);
                    p += 8;
                    if (sub > size - p)
                        break;
                    char val[128] = {0};
                    size_t copy = sub < sizeof(val) - 1 ? sub : sizeof(val) - 1;
                    memcpy(val, blk + p, copy);
                    trim_inplace(val);
                    if (!memcmp(blk + p - 8, "INAM", 4)) {
                        set_if_empty(out->title, sizeof(out->title), val);
                        out->has_tags = true;
                    } else if (!memcmp(blk + p - 8, "IART", 4)) {
                        set_if_empty(out->artist, sizeof(out->artist), val);
                        out->has_tags = true;
                    } else if (!memcmp(blk + p - 8, "IPRD", 4)) {
                        set_if_empty(out->album, sizeof(out->album), val);
                        out->has_tags = true;
                    } else if (!memcmp(blk + p - 8, "IGNR", 4)) {
                        set_if_empty(out->genre, sizeof(out->genre), val);
                        out->has_tags = true;
                    } else if (!memcmp(blk + p - 8, "ICRD", 4)) {
                        int y = parse_leading_int(val);
                        if (!out->year && y >= 1000 && y <= 2999) {
                            out->year = y;
                            out->has_tags = true;
                        }
                    } else if (!memcmp(blk + p - 8, "ITRK", 4)) {
                        int n = parse_leading_int(val);
                        if (!out->track_number && n > 0) {
                            out->track_number = n;
                            out->has_tags = true;
                        }
                    }
                    p += sub + (sub & 1u);
                }
            }
            free(blk);
        } else if (!memcmp(ch, "id3 ", 4) || !memcmp(ch, "ID3 ", 4)) {
            parse_id3v2_fp(fp, data_pos, out, lyrics_out);
        }
        off_t next = data_pos + (off_t)size + (off_t)(size & 1u);
        if (next <= pos)
            break;
        pos = next;
    }
}

static void read_tags_and_lyrics(const char *path, sonix_tags_t *out, char **lyrics_out)
{
    memset(out, 0, sizeof(*out));
    if (lyrics_out)
        *lyrics_out = NULL;
    if (!path || !path[0])
        return;
    FILE *fp = fopen(path, "rb");
    if (!fp)
        return;

    const char *ext = strrchr(path, '.');
    if (ext && !strcasecmp(ext, ".flac")) {
        parse_flac_fp(fp, out, lyrics_out);
    } else if (ext && !strcasecmp(ext, ".ogg")) {
        parse_ogg_fp(fp, out, lyrics_out);
    } else if (ext && !strcasecmp(ext, ".wav")) {
        parse_wav_fp(fp, out, lyrics_out);
    } else {
        parse_id3v2_fp(fp, 0, out, lyrics_out);
        parse_id3v1_fp(fp, out);
    }
    fclose(fp);
}

void sonix_tags_read(const char *path, sonix_tags_t *out)
{
    char cue[1024];unsigned number;
    if (epass_cue_ref_id(path,cue,sizeof cue,&number)) {
        epass_cue_ref_t ref;
        memset(out,0,sizeof *out);
        if (!epass_cue_ref_resolve(path,&ref)) return;
        read_tags_and_lyrics(ref.audio,out,NULL);
        if (*ref.title) snprintf(out->title,sizeof out->title,"%.*s",(int)sizeof out->title-1,ref.title);
        if (*ref.performer) snprintf(out->artist,sizeof out->artist,"%.*s",(int)sizeof out->artist-1,ref.performer);
        if (*ref.album) snprintf(out->album,sizeof out->album,"%.*s",(int)sizeof out->album-1,ref.album);
        if (*ref.album_artist) snprintf(out->album_artist,sizeof out->album_artist,"%.*s",(int)sizeof out->album_artist-1,ref.album_artist);
        out->track_number=(int)ref.number;
        out->has_tags=true;
        return;
    }
    read_tags_and_lyrics(path, out, NULL);
}

char *sonix_tags_read_lyrics(const char *path)
{
    sonix_tags_t tmp;
    char *lyrics = NULL;
    read_tags_and_lyrics(path, &tmp, &lyrics);
    return lyrics;
}

const char *sonix_tags_display_artist(const sonix_tags_t *tags)
{
    if (!tags)
        return "";
    if (tags->artist[0])
        return tags->artist;
    if (tags->album_artist[0])
        return tags->album_artist;
    return "";
}
