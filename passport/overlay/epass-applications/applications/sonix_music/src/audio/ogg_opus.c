#include "ogg_opus.h"

#include <string.h>

static uint16_t rd_le16(const uint8_t *p)
{
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static int next_ogg_page(ogg_opus_t *o, ogg_page *pg)
{
    while (ogg_sync_pageout(&o->oy, pg) != 1) {
        if (o->eof)
            return 0;
        char *buf = ogg_sync_buffer(&o->oy, 4096);
        if (!buf)
            return -1;
        size_t got = fread(buf, 1, 4096, o->file);
        if (got == 0) {
            o->eof = true;
            return 0;
        }
        ogg_sync_wrote(&o->oy, (long)got);
    }
    return 1;
}

static bool next_ogg_packet(ogg_opus_t *o, ogg_packet *pkt)
{
    for (;;) {
        int rc = ogg_stream_packetout(&o->os, pkt);
        if (rc == 1)
            return true;
        if (rc < 0)
            continue;
        ogg_page pg;
        if (next_ogg_page(o, &pg) != 1)
            return false;
        if (ogg_page_serialno(&pg) == o->serial)
            ogg_stream_pagein(&o->os, &pg);
    }
}

static uint64_t scan_last_granule(FILE *file, long file_size, int serial)
{
    long start = file_size > 65536L ? (file_size - 65536L) : 0L;
    if (fseeko(file, start, SEEK_SET) != 0)
        return 0;
    ogg_sync_state oy;
    ogg_sync_init(&oy);
    uint64_t last = 0;
    for (;;) {
        char *buf = ogg_sync_buffer(&oy, 4096);
        if (!buf)
            break;
        size_t got = fread(buf, 1, 4096, file);
        if (got == 0)
            break;
        ogg_sync_wrote(&oy, (long)got);
        ogg_page pg;
        while (ogg_sync_pageout(&oy, &pg) == 1) {
            if (ogg_page_serialno(&pg) == serial) {
                ogg_int64_t g = ogg_page_granulepos(&pg);
                if (g > 0)
                    last = (uint64_t)g;
            }
        }
    }
    ogg_sync_clear(&oy);
    return last;
}

bool ogg_opus_open(ogg_opus_t *o, FILE *file, unsigned *out_rate)
{
    if (!o || !file)
        return false;
    memset(o, 0, sizeof(*o));
    o->file = file;
    if (fseeko(file, 0, SEEK_END) == 0)
        o->file_size = (long)ftello(file);
    fseeko(file, 0, SEEK_SET);

    ogg_sync_init(&o->oy);
    o->sync_init = true;

    ogg_page pg;
    if (next_ogg_page(o, &pg) != 1) {
        ogg_opus_close(o);
        return false;
    }
    o->serial = ogg_page_serialno(&pg);
    ogg_stream_init(&o->os, o->serial);
    o->stream_init = true;
    ogg_stream_pagein(&o->os, &pg);

    ogg_packet pkt;
    if (!next_ogg_packet(o, &pkt) || pkt.bytes < 19 || memcmp(pkt.packet, "OpusHead", 8) != 0) {
        ogg_opus_close(o);
        return false;
    }
    o->channels = pkt.packet[9];
    if (o->channels < 1u || o->channels > 2u) {
        ogg_opus_close(o);
        return false;
    }
    o->pre_skip = rd_le16(pkt.packet + 10);

    /* OpusTags packet */
    if (!next_ogg_packet(o, &pkt) || pkt.bytes < 8 || memcmp(pkt.packet, "OpusTags", 8) != 0) {
        ogg_opus_close(o);
        return false;
    }
    o->data_start = (long)ftello(file) - (long)(o->oy.fill - o->oy.returned);
    if (o->data_start < 0)
        o->data_start = 0;

    int err = 0;
    o->dec = opus_decoder_create(48000, (int)o->channels, &err);
    if (!o->dec || err != OPUS_OK) {
        ogg_opus_close(o);
        return false;
    }
    o->skip_left = o->pre_skip;

    long saved = (long)ftello(file);
    uint64_t last_g = scan_last_granule(file, o->file_size, o->serial);
    if (last_g > o->pre_skip)
        o->total_samples = last_g - o->pre_skip;
    fseeko(file, saved, SEEK_SET);

    if (out_rate)
        *out_rate = 48000u;
    return true;
}

void ogg_opus_close(ogg_opus_t *o)
{
    if (!o)
        return;
    if (o->dec) {
        opus_decoder_destroy(o->dec);
        o->dec = NULL;
    }
    if (o->stream_init) {
        ogg_stream_clear(&o->os);
        o->stream_init = false;
    }
    if (o->sync_init) {
        ogg_sync_clear(&o->oy);
        o->sync_init = false;
    }
    o->file = NULL;
}

static bool decode_next_opus_packet(ogg_opus_t *o)
{
    opus_int16 tmp[OPUS_MAX_FRAME_SAMPLES * 2];
    ogg_packet pkt;
    while (next_ogg_packet(o, &pkt)) {
        int n = opus_decode(o->dec, pkt.packet, (opus_int32)pkt.bytes, tmp, OPUS_MAX_FRAME_SAMPLES, 0);
        if (n <= 0)
            continue;
        unsigned start = 0;
        if (o->skip_left > 0) {
            if ((unsigned)n <= o->skip_left) {
                o->skip_left -= (unsigned)n;
                continue;
            }
            start = o->skip_left;
            o->skip_left = 0;
        }
        unsigned out_n = (unsigned)n - start;
        if (o->channels == 2u) {
            for (unsigned i = 0; i < out_n; ++i) {
                unsigned si = start + i;
                o->pcm_buf[2u * i + 0u] = (int32_t)tmp[2u * si + 0u] << 16;
                o->pcm_buf[2u * i + 1u] = (int32_t)tmp[2u * si + 1u] << 16;
            }
        } else {
            for (unsigned i = 0; i < out_n; ++i) {
                int32_t s = (int32_t)tmp[start + i] << 16;
                o->pcm_buf[2u * i + 0u] = s;
                o->pcm_buf[2u * i + 1u] = s;
            }
        }
        o->pcm_off = 0;
        o->pcm_len = out_n;
        return true;
    }
    return false;
}

unsigned ogg_opus_read_s32(ogg_opus_t *o, int32_t *out_lr, unsigned want_frames)
{
    if (!o || !o->dec || !out_lr || want_frames == 0)
        return 0;
    unsigned written = 0;
    while (written < want_frames) {
        if (o->pcm_off < o->pcm_len) {
            unsigned avail = o->pcm_len - o->pcm_off;
            unsigned take = want_frames - written;
            if (take > avail)
                take = avail;
            memcpy(out_lr + (size_t)written * 2u,
                   o->pcm_buf + (size_t)o->pcm_off * 2u,
                   (size_t)take * 2u * sizeof(int32_t));
            o->pcm_off += take;
            written += take;
        } else {
            if (!decode_next_opus_packet(o))
                break;
        }
    }
    return written;
}

bool ogg_opus_seek_frame(ogg_opus_t *o, uint64_t target_sample)
{
    if (!o || !o->dec || !o->file || o->total_samples == 0 || target_sample >= o->total_samples)
        return false;
    long lo = o->data_start;
    long hi = o->file_size;
    uint64_t target_g = target_sample + o->pre_skip;
    long best_off = o->data_start;

    for (int iter = 0; iter < 16 && lo + 2048 < hi; ++iter) {
        long mid = lo + (hi - lo) / 2;
        if (fseeko(o->file, mid, SEEK_SET) != 0)
            break;
        ogg_sync_reset(&o->oy);
        o->eof = false;
        ogg_page pg;
        bool found = false;
        while (next_ogg_page(o, &pg) == 1) {
            if (ogg_page_serialno(&pg) == o->serial) {
                ogg_int64_t g = ogg_page_granulepos(&pg);
                if (g >= 0) {
                    if ((uint64_t)g <= target_g) {
                        best_off = (long)ftello(o->file) - (long)(o->oy.fill - o->oy.returned) - pg.header_len - pg.body_len;
                        if (best_off < o->data_start)
                            best_off = o->data_start;
                        lo = mid;
                    } else {
                        hi = mid;
                    }
                    found = true;
                    break;
                }
            }
        }
        if (!found)
            hi = mid;
    }

    if (fseeko(o->file, best_off, SEEK_SET) != 0)
        return false;
    ogg_sync_reset(&o->oy);
    ogg_stream_reset(&o->os);
    opus_decoder_ctl(o->dec, OPUS_RESET_STATE);
    o->eof = false;
    o->pcm_off = 0;
    o->pcm_len = 0;
    o->skip_left = 3840u; /* 80 ms Opus pre-roll warm-up */
    return true;
}

unsigned ogg_opus_duration(const char *path, unsigned *out_kbps)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return 0;
    ogg_opus_t o;
    if (!ogg_opus_open(&o, f, NULL)) {
        fclose(f);
        return 0;
    }
    uint64_t samples = o.total_samples;
    long fsize = o.file_size;
    ogg_opus_close(&o);
    fclose(f);
    if (samples == 0)
        return 0;
    unsigned sec = (unsigned)((samples + 47999ULL) / 48000ULL);
    if (out_kbps && sec > 0 && fsize > 0)
        *out_kbps = (unsigned)(((uint64_t)fsize * 8ULL) / ((uint64_t)sec * 1000ULL));
    return sec;
}
