#define _POSIX_C_SOURCE 200809L
#define _FILE_OFFSET_BITS 64
#include "duration.h"
#include "aac_m4a.h"
#include "ogg_opus.h"
#include "ogg_tremor.h"
#include "pcm_aiff.h"

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/types.h>

static uint32_t be32(const unsigned char *data)
{
    return (uint32_t)data[0] << 24 | (uint32_t)data[1] << 16 |
           (uint32_t)data[2] << 8 | data[3];
}

typedef struct {
    unsigned bitrate_kbps, sample_rate, samples_per_frame, frame_bytes;
    unsigned side_bytes;
    bool mono, crc;
} mp3_frame_t;

static bool parse_frame(const unsigned char *data, mp3_frame_t *frame)
{
    static const unsigned br1[16] = {
        0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 0
    };
    static const unsigned br2[16] = {
        0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0
    };
    static const unsigned rates[3] = {44100, 48000, 32000};
    uint32_t h = be32(data);
    if ((h & 0xffe00000u) != 0xffe00000u)
        return false;
    unsigned version = (h >> 19) & 3;
    unsigned layer = (h >> 17) & 3;
    unsigned br = (h >> 12) & 15;
    unsigned sr = (h >> 10) & 3;
    if (version == 1 || layer != 1 || br == 0 || br == 15 || sr == 3)
        return false;
    bool mpeg1 = version == 3;
    frame->bitrate_kbps = mpeg1 ? br1[br] : br2[br];
    frame->sample_rate = rates[sr] >> (version == 3 ? 0 : version == 2 ? 1 : 2);
    frame->samples_per_frame = mpeg1 ? 1152 : 576;
    frame->frame_bytes = (mpeg1 ? 144000u : 72000u) * frame->bitrate_kbps /
                         frame->sample_rate + ((h >> 9) & 1);
    frame->mono = ((h >> 6) & 3) == 3;
    frame->crc = ((h >> 16) & 1) == 0;
    frame->side_bytes = mpeg1 ? (frame->mono ? 17 : 32) : (frame->mono ? 9 : 17);
    return frame->frame_bytes >= 24;
}

unsigned music_mp3_duration(const char *path)
{
    FILE *file = fopen(path, "rb");
    if (!file)
        return 0;
    if (fseeko(file, 0, SEEK_END) != 0) {
        fclose(file);
        return 0;
    }
    off_t size = ftello(file);
    if (size < 32 || fseeko(file, 0, SEEK_SET) != 0) {
        fclose(file);
        return 0;
    }
    unsigned char tag[10];
    off_t start = 0;
    if (fread(tag, 1, sizeof(tag), file) == sizeof(tag) && !memcmp(tag, "ID3", 3)) {
        start = 10 + ((off_t)(tag[6] & 0x7f) << 21) +
                ((off_t)(tag[7] & 0x7f) << 14) +
                ((off_t)(tag[8] & 0x7f) << 7) + (tag[9] & 0x7f);
        if (tag[5] & 0x10)
            start += 10;
    }
    if (start >= size || fseeko(file, start, SEEK_SET) != 0) {
        fclose(file);
        return 0;
    }
    unsigned char window[65536];
    size_t length = fread(window, 1, sizeof(window), file);
    fclose(file);
    for (size_t i = 0; i + 64 < length; ++i) {
        mp3_frame_t frame;
        if (!parse_frame(window + i, &frame))
            continue;
        if (i + frame.frame_bytes + 4 < length) {
            mp3_frame_t next;
            if (!parse_frame(window + i + frame.frame_bytes, &next) ||
                next.sample_rate != frame.sample_rate)
                continue;
        }
        unsigned xing = 4 + (frame.crc ? 2 : 0) + frame.side_bytes;
        uint64_t frames = 0;
        if (i + xing + 12 <= length &&
            (!memcmp(window + i + xing, "Xing", 4) ||
             !memcmp(window + i + xing, "Info", 4)) &&
            (be32(window + i + xing + 4) & 1))
            frames = be32(window + i + xing + 8);
        if (!frames && i + 54 <= length && !memcmp(window + i + 36, "VBRI", 4))
            frames = be32(window + i + 50);
        uint64_t seconds;
        if (frames)
            seconds = (frames * frame.samples_per_frame + frame.sample_rate / 2) /
                      frame.sample_rate;
        else
            seconds = ((uint64_t)(size - start - (off_t)i) * 8 +
                       frame.bitrate_kbps * 500) /
                      (frame.bitrate_kbps * 1000);
        return seconds > UINT32_MAX ? 0 : (unsigned)(seconds ? seconds : 1);
    }
    return 0;
}

static uint32_t le32_d(const unsigned char *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint16_t le16_d(const unsigned char *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

void music_track_format_info(const char *path, unsigned duration_sec,
                             char *format_out, size_t format_cap,
                             char *bitrate_out, size_t bitrate_cap)
{
    if (format_out && format_cap)
        format_out[0] = '\0';
    if (bitrate_out && bitrate_cap)
        bitrate_out[0] = '\0';
    if (!path || !path[0])
        return;

    struct stat st;
    off_t fsize = (stat(path, &st) == 0) ? st.st_size : 0;
    const char *ext = strrchr(path, '.');

    if (ext && !strcasecmp(ext, ".flac")) {
        FILE *fp = fopen(path, "rb");
        if (fp) {
            unsigned char hdr[42];
            if (fread(hdr, 1, sizeof(hdr), fp) == sizeof(hdr) &&
                !memcmp(hdr, "fLaC", 4) && (hdr[4] & 0x7fu) == 0) {
                const unsigned char *si = hdr + 8;
                unsigned sr = ((unsigned)si[10] << 12) | ((unsigned)si[11] << 4) | (si[12] >> 4);
                unsigned ch = ((si[12] >> 1) & 7u) + 1u;
                unsigned bits = (((si[12] & 1u) << 4) | (si[13] >> 4)) + 1u;
                if (format_out && format_cap)
                    snprintf(format_out, format_cap, "FLAC · %u bit / %.1f kHz · %uch",
                             bits, (double)sr / 1000.0, ch);
            }
            fclose(fp);
        }
        if (bitrate_out && bitrate_cap && duration_sec > 0 && fsize > 0) {
            unsigned kbps = (unsigned)(((uint64_t)fsize * 8ULL) / ((uint64_t)duration_sec * 1000ULL));
            if (kbps > 0)
                snprintf(bitrate_out, bitrate_cap, "%u kbps", kbps);
        }
        if (format_out && format_cap && !format_out[0])
            snprintf(format_out, format_cap, "FLAC");
        return;
    }

    if (ext && !strcasecmp(ext, ".wav")) {
        FILE *fp = fopen(path, "rb");
        if (fp) {
            unsigned char riff[12];
            if (fread(riff, 1, 12, fp) == 12 && !memcmp(riff, "RIFF", 4) && !memcmp(riff + 8, "WAVE", 4)) {
                off_t pos = 12;
                for (int iter = 0; iter < 16; ++iter) {
                    unsigned char ch[8];
                    if (fseeko(fp, pos, SEEK_SET) != 0 || fread(ch, 1, 8, fp) != 8)
                        break;
                    uint32_t sz = le32_d(ch + 4);
                    if (!memcmp(ch, "fmt ", 4) && sz >= 16) {
                        unsigned char fmt[16];
                        if (fread(fmt, 1, 16, fp) == 16) {
                            unsigned channels = le16_d(fmt + 2);
                            unsigned sr = le32_d(fmt + 4);
                            unsigned bits = le16_d(fmt + 14);
                            if (format_out && format_cap)
                                snprintf(format_out, format_cap, "WAV · %u bit / %.1f kHz · %uch",
                                         bits, (double)sr / 1000.0, channels);
                        }
                        break;
                    }
                    off_t next = pos + 8 + (off_t)sz + (off_t)(sz & 1u);
                    if (next <= pos)
                        break;
                    pos = next;
                }
            }
            fclose(fp);
        }
        if (bitrate_out && bitrate_cap && duration_sec > 0 && fsize > 0) {
            unsigned kbps = (unsigned)(((uint64_t)fsize * 8ULL) / ((uint64_t)duration_sec * 1000ULL));
            if (kbps > 0)
                snprintf(bitrate_out, bitrate_cap, "%u kbps", kbps);
        }
        if (format_out && format_cap && !format_out[0])
            snprintf(format_out, format_cap, "WAV");
        return;
    }

    if (ext && !strcasecmp(ext, ".ogg")) {
        FILE *f = fopen(path, "rb");
        ogg_tremor_t t;
        unsigned rate = 0;
        if (f && ogg_tremor_open(&t, f, &rate)) {
            ogg_int64_t ms = ov_time_total(&t.vf, -1);
            unsigned kbps = (ms > 500 && fsize > 0)
                                ? (unsigned)(((uint64_t)fsize * 8ULL) / (uint64_t)ms)
                                : 0;
            if (format_out && format_cap) {
                if (kbps > 0)
                    snprintf(format_out, format_cap, "%u kbps OGG · %u.%u kHz",
                             kbps, rate / 1000u, (rate % 1000u) / 100u);
                else
                    snprintf(format_out, format_cap, "OGG Vorbis · %u.%u kHz",
                             rate / 1000u, (rate % 1000u) / 100u);
            }
            ogg_tremor_close(&t);
            fclose(f);
        } else {
            if (f)
                fclose(f);
            if (format_out && format_cap)
                snprintf(format_out, format_cap, "OGG Vorbis");
        }
        return;
    }

    if (ext && !strcasecmp(ext, ".opus")) {
        unsigned kbps = 0;
        ogg_opus_duration(path, &kbps);
        if (format_out && format_cap) {
            if (kbps > 0)
                snprintf(format_out, format_cap, "%u kbps Opus · 48.0 kHz", kbps);
            else
                snprintf(format_out, format_cap, "Opus · 48.0 kHz");
        }
        return;
    }

    if (ext && (!strcasecmp(ext, ".m4a") || !strcasecmp(ext, ".aac"))) {
        bool is_m4a = !strcasecmp(ext, ".m4a");
        unsigned rate = 0, kbps = 0;
        aac_m4a_duration(path, is_m4a, &rate, &kbps);
        if (format_out && format_cap) {
            if (kbps > 0 && rate > 0)
                snprintf(format_out, format_cap, "%u kbps AAC · %u.%u kHz",
                         kbps, rate / 1000u, (rate % 1000u) / 100u);
            else if (rate > 0)
                snprintf(format_out, format_cap, "AAC · %u.%u kHz",
                         rate / 1000u, (rate % 1000u) / 100u);
            else
                snprintf(format_out, format_cap, is_m4a ? "M4A / AAC" : "AAC");
        }
        return;
    }

    if (ext && (!strcasecmp(ext, ".aiff") || !strcasecmp(ext, ".aif"))) {
        unsigned rate = 0, bits = 0, kbps = 0;
        pcm_aiff_duration(path, &rate, &bits, &kbps);
        if (format_out && format_cap) {
            if (rate > 0 && bits > 0)
                snprintf(format_out, format_cap, "%u-bit AIFF · %u.%u kHz",
                         bits, rate / 1000u, (rate % 1000u) / 100u);
            else
                snprintf(format_out, format_cap, "AIFF PCM");
        }
        return;
    }

    /* MP3: inspect first valid frame */
    FILE *fp = fopen(path, "rb");
    if (fp) {
        unsigned char tag[10];
        off_t start = 0;
        if (fread(tag, 1, sizeof(tag), fp) == sizeof(tag) && !memcmp(tag, "ID3", 3)) {
            start = 10 + ((off_t)(tag[6] & 0x7f) << 21) + ((off_t)(tag[7] & 0x7f) << 14) +
                    ((off_t)(tag[8] & 0x7f) << 7) + (tag[9] & 0x7f);
            if (tag[5] & 0x10)
                start += 10;
        }
        if (fseeko(fp, start, SEEK_SET) == 0) {
            unsigned char window[16384];
            size_t len = fread(window, 1, sizeof(window), fp);
            for (size_t i = 0; i + 64 < len; ++i) {
                mp3_frame_t frame;
                if (!parse_frame(window + i, &frame))
                    continue;
                if (i + frame.frame_bytes + 4 < len) {
                    mp3_frame_t next;
                    if (!parse_frame(window + i + frame.frame_bytes, &next) ||
                        next.sample_rate != frame.sample_rate)
                        continue;
                }
                unsigned xing = 4 + (frame.crc ? 2 : 0) + frame.side_bytes;
                bool is_vbr = (i + xing + 12 <= len &&
                               (!memcmp(window + i + xing, "Xing", 4) ||
                                !memcmp(window + i + xing, "Info", 4))) ||
                              (i + 54 <= len && !memcmp(window + i + 36, "VBRI", 4));
                unsigned kbps = frame.bitrate_kbps;
                if (is_vbr && duration_sec > 0 && fsize > start) {
                    unsigned avg = (unsigned)(((uint64_t)(fsize - start) * 8ULL) /
                                              ((uint64_t)duration_sec * 1000ULL));
                    if (avg > 0)
                        kbps = avg;
                }
                if (format_out && format_cap)
                    snprintf(format_out, format_cap, "%u kbps MP3 · %.1f kHz",
                             kbps, (double)frame.sample_rate / 1000.0);
                break;
            }
        }
        fclose(fp);
    }
    if (format_out && format_cap && !format_out[0])
        snprintf(format_out, format_cap, "MP3");
}

unsigned music_ogg_duration(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return 0;
    ogg_tremor_t t;
    if (!ogg_tremor_open(&t, f, NULL)) {
        fclose(f);
        return 0;
    }
    ogg_int64_t ms = ov_time_total(&t.vf, -1);
    ogg_tremor_close(&t);
    fclose(f);
    if (ms <= 0)
        return 0;
    unsigned s = (unsigned)((ms + 500) / 1000);
    return s ? s : 1;
}
