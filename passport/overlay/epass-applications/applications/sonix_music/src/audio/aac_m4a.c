#include "aac_m4a.h"

#include <stdlib.h>
#include <string.h>

static uint32_t rd_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static uint64_t rd_be64(const uint8_t *p)
{
    return ((uint64_t)rd_be32(p) << 32) | (uint64_t)rd_be32(p + 4);
}

typedef struct {
    uint32_t timescale;
    uint64_t mdhd_dur;
    uint64_t media_start;
    uint8_t asc[64];
    unsigned asc_len;
    bool has_mp4a;

    uint32_t *stsz;
    uint32_t stsz_uniform;
    uint32_t sample_count;

    uint32_t *stsc_first;
    uint32_t *stsc_count;
    uint32_t stsc_entries;

    uint64_t *stco;
    uint32_t stco_entries;
} m4a_track_t;

static bool read_box_hdr(FILE *f, uint64_t end, uint64_t *body_start, uint64_t *box_end, char type[4])
{
    uint64_t pos = (uint64_t)ftello(f);
    if (pos + 8 > end)
        return false;
    uint8_t h[8];
    if (fread(h, 1, 8, f) != 8)
        return false;
    uint64_t size = rd_be32(h);
    memcpy(type, h + 4, 4);
    uint64_t hdr_len = 8;
    if (size == 1) {
        uint8_t ext[8];
        if (pos + 16 > end || fread(ext, 1, 8, f) != 8)
            return false;
        size = rd_be64(ext);
        hdr_len = 16;
    } else if (size == 0) {
        size = end - pos;
    }
    if (size < hdr_len || pos + size > end)
        return false;
    *body_start = pos + hdr_len;
    *box_end = pos + size;
    return true;
}

static uint32_t read_mp4_descr_len(const uint8_t **p, const uint8_t *end)
{
    uint32_t len = 0;
    for (int i = 0; i < 4 && *p < end; ++i) {
        uint8_t b = *(*p)++;
        len = (len << 7) | (b & 0x7Fu);
        if (!(b & 0x80u))
            break;
    }
    return len;
}

static void parse_esds(const uint8_t *buf, size_t len, m4a_track_t *tr)
{
    if (len < 4)
        return;
    const uint8_t *p = buf + 4;
    const uint8_t *end = buf + len;
    while (p < end) {
        uint8_t tag = *p++;
        uint32_t dlen = read_mp4_descr_len(&p, end);
        if (p + dlen > end)
            break;
        if (tag == 0x03) { /* ES_Descr */
            if (dlen < 3) break;
            p += 2;
            uint8_t flags = *p++;
            if (flags & 0x80u) { if (p + 2 <= end) p += 2; }
            if (flags & 0x40u) { if (p < end) { uint8_t ul = *p++; p += ul; } }
            if (flags & 0x20u) { if (p + 2 <= end) p += 2; }
        } else if (tag == 0x04) { /* DecoderConfigDescr */
            if (dlen < 13) break;
            p += 13;
        } else if (tag == 0x05) { /* DecoderSpecificInfo (ASC) */
            unsigned n = dlen < sizeof(tr->asc) ? (unsigned)dlen : (unsigned)sizeof(tr->asc);
            memcpy(tr->asc, p, n);
            tr->asc_len = n;
            return;
        } else {
            p += dlen;
        }
    }
}

static void parse_stbl(FILE *f, uint64_t start, uint64_t end, m4a_track_t *tr)
{
    fseeko(f, (off_t)start, SEEK_SET);
    uint64_t bstart, bend;
    char type[4];
    while (read_box_hdr(f, end, &bstart, &bend, type)) {
        uint64_t blen = bend - bstart;
        if (memcmp(type, "stsd", 4) == 0 && blen >= 16) {
            uint8_t hdr[8];
            if (fread(hdr, 1, 8, f) == 8) {
                uint64_t e_start, e_end;
                char etype[4];
                if (read_box_hdr(f, bend, &e_start, &e_end, etype) &&
                    memcmp(etype, "mp4a", 4) == 0 && e_end - e_start >= 28) {
                    tr->has_mp4a = true;
                    fseeko(f, (off_t)(e_start + 28), SEEK_SET);
                    uint64_t cstart, cend;
                    char ctype[4];
                    while (read_box_hdr(f, e_end, &cstart, &cend, ctype)) {
                        if (memcmp(ctype, "esds", 4) == 0 && cend - cstart <= 512) {
                            uint8_t buf[512];
                            size_t r = (size_t)(cend - cstart);
                            if (fread(buf, 1, r, f) == r)
                                parse_esds(buf, r, tr);
                        }
                        fseeko(f, (off_t)cend, SEEK_SET);
                    }
                }
            }
        } else if (memcmp(type, "stsz", 4) == 0 && blen >= 12) {
            uint8_t hdr[12];
            if (fread(hdr, 1, 12, f) == 12) {
                tr->stsz_uniform = rd_be32(hdr + 4);
                uint32_t count = rd_be32(hdr + 8);
                if (count > 0 && count <= 2000000u) {
                    tr->sample_count = count;
                    if (tr->stsz_uniform == 0 && blen >= 12u + (uint64_t)count * 4u) {
                        tr->stsz = malloc((size_t)count * sizeof(uint32_t));
                        if (tr->stsz && fread(tr->stsz, 4, count, f) == count) {
                            for (uint32_t i = 0; i < count; ++i) {
                                uint8_t *bp = (uint8_t *)&tr->stsz[i];
                                tr->stsz[i] = rd_be32(bp);
                            }
                        }
                    }
                }
            }
        } else if (memcmp(type, "stsc", 4) == 0 && blen >= 8) {
            uint8_t hdr[8];
            if (fread(hdr, 1, 8, f) == 8) {
                uint32_t entries = rd_be32(hdr + 4);
                if (entries > 0 && entries <= 500000u && blen >= 8u + (uint64_t)entries * 12u) {
                    tr->stsc_first = malloc((size_t)entries * sizeof(uint32_t));
                    tr->stsc_count = malloc((size_t)entries * sizeof(uint32_t));
                    if (tr->stsc_first && tr->stsc_count) {
                        tr->stsc_entries = entries;
                        for (uint32_t i = 0; i < entries; ++i) {
                            uint8_t row[12];
                            if (fread(row, 1, 12, f) != 12) {
                                tr->stsc_entries = i;
                                break;
                            }
                            tr->stsc_first[i] = rd_be32(row);
                            tr->stsc_count[i] = rd_be32(row + 4);
                        }
                    }
                }
            }
        } else if ((memcmp(type, "stco", 4) == 0 || memcmp(type, "co64", 4) == 0) && blen >= 8) {
            bool is64 = memcmp(type, "co64", 4) == 0;
            uint8_t hdr[8];
            if (fread(hdr, 1, 8, f) == 8) {
                uint32_t entries = rd_be32(hdr + 4);
                size_t esz = is64 ? 8u : 4u;
                if (entries > 0 && entries <= 1000000u && blen >= 8u + (uint64_t)entries * esz) {
                    tr->stco = malloc((size_t)entries * sizeof(uint64_t));
                    if (tr->stco) {
                        tr->stco_entries = entries;
                        for (uint32_t i = 0; i < entries; ++i) {
                            uint8_t b[8];
                            if (fread(b, 1, esz, f) != esz) {
                                tr->stco_entries = i;
                                break;
                            }
                            tr->stco[i] = is64 ? rd_be64(b) : (uint64_t)rd_be32(b);
                        }
                    }
                }
            }
        }
        fseeko(f, (off_t)bend, SEEK_SET);
    }
}

static void free_m4a_track(m4a_track_t *tr);

static void parse_elst(FILE *f, uint64_t length, m4a_track_t *tr)
{
    uint8_t header[8], entry[20];
    if (length < sizeof(header) || fread(header, 1, sizeof(header), f) != sizeof(header))
        return;
    if (header[0] > 1)
        return;
    unsigned nbytes = header[0] ? 20 : 12;
    uint32_t entries = rd_be32(header + 4);
    if (entries > (length - sizeof(header)) / nbytes)
        return;
    for (uint32_t i = 0; i < entries; ++i) {
        if (fread(entry, 1, nbytes, f) != nbytes)
            return;
        uint64_t offset = header[0] ? rd_be64(entry + 8) : rd_be32(entry + 4);
        if (offset < (header[0] ? (UINT64_C(1) << 63) : (UINT64_C(1) << 31))) {
            tr->media_start = offset;
            return;
        }
    }
}

static void parse_container(FILE *f, uint64_t start, uint64_t end, m4a_track_t *tr)
{
    fseeko(f, (off_t)start, SEEK_SET);
    uint64_t bstart, bend;
    char type[4];
    while (read_box_hdr(f, end, &bstart, &bend, type)) {
        if (memcmp(type, "mdhd", 4) == 0 && bend - bstart >= 24) {
            uint8_t buf[32];
            size_t r = (bend - bstart) < sizeof(buf) ? (size_t)(bend - bstart) : sizeof(buf);
            if (fread(buf, 1, r, f) == r) {
                uint8_t ver = buf[0];
                if (ver == 0 && r >= 20) {
                    tr->timescale = rd_be32(buf + 12);
                    tr->mdhd_dur = rd_be32(buf + 16);
                } else if (ver == 1 && r >= 32) {
                    tr->timescale = rd_be32(buf + 20);
                    tr->mdhd_dur = rd_be64(buf + 24);
                }
            }
        } else if (memcmp(type, "stbl", 4) == 0) {
            parse_stbl(f, bstart, bend, tr);
        } else if (memcmp(type, "elst", 4) == 0) {
            parse_elst(f, bend - bstart, tr);
        } else if (memcmp(type, "trak", 4) == 0) {
            m4a_track_t track = {0};
            parse_container(f, bstart, bend, &track);
            if (track.has_mp4a) {
                *tr = track;
                return;
            }
            free_m4a_track(&track);
        } else if (memcmp(type, "moov", 4) == 0 || memcmp(type, "edts", 4) == 0 ||
                   memcmp(type, "mdia", 4) == 0 || memcmp(type, "minf", 4) == 0) {
            parse_container(f, bstart, bend, tr);
            if (tr->has_mp4a && memcmp(type, "moov", 4) == 0)
                return;
        }
        fseeko(f, (off_t)bend, SEEK_SET);
    }
}

static void free_m4a_track(m4a_track_t *tr)
{
    free(tr->stsz);
    free(tr->stsc_first);
    free(tr->stsc_count);
    free(tr->stco);
    memset(tr, 0, sizeof(*tr));
}

static bool build_m4a_samples(aac_m4a_t *a, FILE *f)
{
    m4a_track_t tr = {0};
    parse_container(f, 0, (uint64_t)a->file_size, &tr);
    if (!tr.has_mp4a || tr.asc_len == 0 || tr.sample_count == 0 ||
        tr.stco_entries == 0 || tr.stsc_entries == 0 ||
        (!tr.stsz && tr.stsz_uniform == 0)) {
        free_m4a_track(&tr);
        return false;
    }

    a->samples = malloc((size_t)tr.sample_count * sizeof(m4a_sample_t));
    if (!a->samples) {
        free_m4a_track(&tr);
        return false;
    }

    uint32_t s_idx = 0;
    uint32_t stsc_i = 0;
    for (uint32_t chunk = 1; chunk <= tr.stco_entries && s_idx < tr.sample_count; ++chunk) {
        while (stsc_i + 1u < tr.stsc_entries && chunk >= tr.stsc_first[stsc_i + 1u])
            stsc_i++;
        uint32_t n_in_chunk = tr.stsc_count[stsc_i];
        uint64_t off = tr.stco[chunk - 1u];
        for (uint32_t j = 0; j < n_in_chunk && s_idx < tr.sample_count; ++j) {
            uint32_t sz = tr.stsz ? tr.stsz[s_idx] : tr.stsz_uniform;
            a->samples[s_idx].offset = off;
            a->samples[s_idx].size = sz;
            off += sz;
            s_idx++;
        }
    }
    a->sample_count = s_idx;

    unsigned long srate = 0;
    unsigned char ch = 0;
    signed char init_rc = (signed char)NeAACDecInit2(a->dec, tr.asc, tr.asc_len, &srate, &ch);
    if (init_rc < 0 || srate == 0) {
        free_m4a_track(&tr);
        return false;
    }
    a->sample_rate = (unsigned)srate;
    a->channels = ch > 2 ? 2u : (unsigned)ch;
    if (tr.timescale > 0 && tr.mdhd_dur > 0)
        a->total_samples = (tr.mdhd_dur * (uint64_t)a->sample_rate) / (uint64_t)tr.timescale;
    else
        a->total_samples = (uint64_t)a->sample_count * 1024ULL;

    if (tr.timescale && tr.media_start <= tr.mdhd_dur &&
        tr.media_start <= UINT64_MAX / a->sample_rate)
        a->media_start_sample = tr.media_start * a->sample_rate / tr.timescale;
    free_m4a_track(&tr);
    return a->sample_count > 0;
}

static long skip_id3v2_adts(FILE *f)
{
    long pos = 0;
    uint8_t hdr[10];
    while (fseeko(f, pos, SEEK_SET) == 0 && fread(hdr, 1, 10, f) == 10) {
        if (hdr[0] != 'I' || hdr[1] != 'D' || hdr[2] != '3')
            break;
        uint32_t sz = ((uint32_t)(hdr[6] & 0x7Fu) << 21) |
                      ((uint32_t)(hdr[7] & 0x7Fu) << 14) |
                      ((uint32_t)(hdr[8] & 0x7Fu) << 7) |
                      (uint32_t)(hdr[9] & 0x7Fu);
        long next = pos + 10L + (long)sz;
        if (hdr[5] & 0x10u) next += 10L;
        if (next <= pos) break;
        pos = next;
    }
    fseeko(f, pos, SEEK_SET);
    return pos;
}

static bool refill_adts(aac_m4a_t *a)
{
    if (a->eof)
        return false;
    size_t rem = a->adts_len > a->adts_pos ? (a->adts_len - a->adts_pos) : 0;
    if (rem > 0 && a->adts_pos > 0)
        memmove(a->adts_buf, a->adts_buf + a->adts_pos, rem);
    a->adts_pos = 0;
    size_t got = fread(a->adts_buf + rem, 1, sizeof(a->adts_buf) - rem, a->file);
    a->adts_len = rem + got;
    if (got == 0)
        a->eof = true;
    return a->adts_len > 0;
}

bool aac_m4a_open(aac_m4a_t *a, FILE *file, bool is_m4a, unsigned *out_rate)
{
    if (!a || !file)
        return false;
    memset(a, 0, sizeof(*a));
    a->file = file;
    a->is_m4a = is_m4a;
    if (fseeko(file, 0, SEEK_END) == 0)
        a->file_size = (long)ftello(file);

    a->dec = NeAACDecOpen();
    if (!a->dec)
        return false;
    a->dec_open = true;

    NeAACDecConfigurationPtr cfg = NeAACDecGetCurrentConfiguration(a->dec);
    cfg->outputFormat = FAAD_FMT_32BIT;
    cfg->downMatrix = 1;
    NeAACDecSetConfiguration(a->dec, cfg);

    if (is_m4a) {
        if (!build_m4a_samples(a, file)) {
            aac_m4a_close(a);
            return false;
        }
    } else {
        a->adts_start = skip_id3v2_adts(file);
        if (!refill_adts(a)) {
            aac_m4a_close(a);
            return false;
        }
        unsigned long srate = 0;
        unsigned char ch = 0;
        long used = NeAACDecInit(a->dec, a->adts_buf, (unsigned long)a->adts_len, &srate, &ch);
        if (used < 0 || srate == 0) {
            aac_m4a_close(a);
            return false;
        }
        a->adts_pos = (size_t)used;
        a->sample_rate = (unsigned)srate;
        a->channels = ch > 2 ? 2u : (unsigned)ch;
    }

    if (out_rate)
        *out_rate = a->sample_rate;
    return a->sample_rate > 0;
}

void aac_m4a_close(aac_m4a_t *a)
{
    if (!a)
        return;
    if (a->dec_open) {
        NeAACDecClose(a->dec);
        a->dec_open = false;
    }
    free(a->samples);
    a->samples = NULL;
    a->file = NULL;
}

static bool decode_next_aac_frame(aac_m4a_t *a)
{
    uint8_t pkt[8192];
    for (;;) {
        NeAACDecFrameInfo info;
        void *pcm = NULL;
        if (a->is_m4a) {
            if (a->sample_idx >= a->sample_count)
                return false;
            m4a_sample_t s = a->samples[a->sample_idx++];
            if (s.size == 0 || s.size > sizeof(pkt))
                continue;
            if (fseeko(a->file, (off_t)s.offset, SEEK_SET) != 0 ||
                fread(pkt, 1, s.size, a->file) != s.size)
                return false;
            pcm = NeAACDecDecode(a->dec, &info, pkt, s.size);
        } else {
            if (a->adts_len - a->adts_pos < 1024 && !a->eof)
                refill_adts(a);
            if (a->adts_pos >= a->adts_len)
                return false;
            pcm = NeAACDecDecode(a->dec, &info,
                                 a->adts_buf + a->adts_pos,
                                 (unsigned long)(a->adts_len - a->adts_pos));
            if (info.bytesconsumed > 0)
                a->adts_pos += info.bytesconsumed;
            else if (info.error != 0)
                a->adts_pos++;
        }
        if (info.error != 0 || !pcm || info.samples == 0 || info.channels == 0)
            continue;
        unsigned ch = info.channels;
        unsigned n = (unsigned)(info.samples / ch);
        if (n > AAC_MAX_FRAME_SAMPLES)
            n = AAC_MAX_FRAME_SAMPLES;
        const int32_t *src = (const int32_t *)pcm;
        if (ch >= 2u) {
            for (unsigned i = 0; i < n; ++i) {
                a->pcm_buf[2u * i + 0u] = src[ch * i + 0u];
                a->pcm_buf[2u * i + 1u] = src[ch * i + 1u];
            }
        } else {
            for (unsigned i = 0; i < n; ++i) {
                a->pcm_buf[2u * i + 0u] = src[i];
                a->pcm_buf[2u * i + 1u] = src[i];
            }
        }
        a->pcm_off = 0;
        a->pcm_len = n;
        return true;
    }
}

unsigned aac_m4a_read_s32(aac_m4a_t *a, int32_t *out_lr, unsigned want_frames)
{
    if (!a || !a->dec_open || !out_lr || want_frames == 0)
        return 0;
    unsigned written = 0;
    while (written < want_frames) {
        if (a->pcm_off < a->pcm_len) {
            unsigned avail = a->pcm_len - a->pcm_off;
            unsigned take = want_frames - written;
            if (take > avail)
                take = avail;
            memcpy(out_lr + (size_t)written * 2u,
                   a->pcm_buf + (size_t)a->pcm_off * 2u,
                   (size_t)take * 2u * sizeof(int32_t));
            a->pcm_off += take;
            written += take;
        } else {
            if (!decode_next_aac_frame(a))
                break;
        }
    }
    return written;
}

bool aac_m4a_seek_frame(aac_m4a_t *a, uint64_t target_sample)
{
    if (!a || !a->dec_open || !a->file || a->sample_rate == 0)
        return false;
    if (a->is_m4a) {
        uint32_t idx = (uint32_t)(target_sample / 1024ULL);
        if (idx >= a->sample_count)
            idx = a->sample_count > 0 ? a->sample_count - 1u : 0u;
        a->sample_idx = idx;
    } else {
        long audio_bytes = a->file_size - a->adts_start;
        long off = a->adts_start;
        if (a->total_samples > 0 && audio_bytes > 0)
            off += (long)(((uint64_t)audio_bytes * target_sample) / a->total_samples);
        if (off < a->adts_start)
            off = a->adts_start;
        if (fseeko(a->file, off, SEEK_SET) != 0)
            return false;
        a->eof = false;
        a->adts_len = 0;
        a->adts_pos = 0;
    }
    NeAACDecPostSeekReset(a->dec, 0);
    a->pcm_off = 0;
    a->pcm_len = 0;
    return true;
}

unsigned aac_m4a_duration(const char *path, bool is_m4a, unsigned *out_rate, unsigned *out_kbps)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return 0;
    aac_m4a_t a;
    if (!aac_m4a_open(&a, f, is_m4a, out_rate)) {
        fclose(f);
        return 0;
    }
    uint64_t samples = a.total_samples;
    long fsize = a.file_size;
    unsigned rate = a.sample_rate;
    aac_m4a_close(&a);
    fclose(f);
    if (samples == 0 || rate == 0)
        return 0;
    unsigned sec = (unsigned)((samples + rate - 1u) / rate);
    if (out_kbps && sec > 0 && fsize > 0)
        *out_kbps = (unsigned)(((uint64_t)fsize * 8ULL) / ((uint64_t)sec * 1000ULL));
    return sec;
}
