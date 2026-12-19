#include "pcm_aiff.h"

#include <string.h>

static uint16_t rd_be16(const uint8_t *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

static uint32_t rd_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

/* Decode 80-bit IEEE 754 extended float sample rate using pure integer shifts */
static unsigned parse_be80_rate(const uint8_t p[10])
{
    int exp = (int)(((p[0] & 0x7Fu) << 8) | p[1]) - 16383;
    if (exp < 0 || exp > 31)
        return 0;
    uint64_t mant = 0;
    for (int i = 0; i < 8; ++i)
        mant = (mant << 8) | p[2 + i];
    return (unsigned)(mant >> (63 - exp));
}

static bool parse_aiff_header(pcm_aiff_t *a, FILE *file)
{
    uint8_t hdr[12];
    if (fseeko(file, 0, SEEK_SET) != 0 || fread(hdr, 1, 12, file) != 12)
        return false;
    if (memcmp(hdr, "FORM", 4) != 0)
        return false;
    bool is_aifc = memcmp(hdr + 8, "AIFC", 4) == 0;
    if (!is_aifc && memcmp(hdr + 8, "AIFF", 4) != 0)
        return false;

    bool have_comm = false, have_ssnd = false;
    uint8_t chdr[8];
    while (fread(chdr, 1, 8, file) == 8) {
        uint32_t csize = rd_be32(chdr + 4);
        long cpos = (long)ftello(file);
        if (memcmp(chdr, "COMM", 4) == 0 && csize >= 18) {
            uint8_t comm[24];
            size_t rlen = csize < sizeof(comm) ? csize : sizeof(comm);
            if (fread(comm, 1, rlen, file) != rlen)
                return false;
            a->channels = rd_be16(comm);
            a->total_frames = rd_be32(comm + 2);
            a->bits_per_sample = rd_be16(comm + 6);
            a->sample_rate = parse_be80_rate(comm + 8);
            a->little_endian = false;
            if (is_aifc && rlen >= 22) {
                if (memcmp(comm + 18, "sowt", 4) == 0)
                    a->little_endian = true;
                else if (memcmp(comm + 18, "NONE", 4) != 0)
                    return false;
            }
            have_comm = true;
        } else if (memcmp(chdr, "SSND", 4) == 0 && csize >= 8) {
            uint8_t ssnd[8];
            if (fread(ssnd, 1, 8, file) != 8)
                return false;
            uint32_t offset = rd_be32(ssnd);
            a->data_start = cpos + 8L + (long)offset;
            have_ssnd = true;
            if (have_comm)
                break;
        }
        long next = cpos + (long)csize + ((csize & 1u) ? 1L : 0L);
        if (fseeko(file, next, SEEK_SET) != 0)
            break;
    }

    if (!have_comm || !have_ssnd || a->sample_rate == 0 ||
        (a->channels != 1u && a->channels != 2u) ||
        (a->bits_per_sample != 8u && a->bits_per_sample != 16u &&
         a->bits_per_sample != 24u && a->bits_per_sample != 32u))
        return false;
    return fseeko(file, a->data_start, SEEK_SET) == 0;
}

bool pcm_aiff_open(pcm_aiff_t *a, FILE *file, unsigned *out_rate)
{
    if (!a || !file)
        return false;
    memset(a, 0, sizeof(*a));
    a->file = file;
    if (!parse_aiff_header(a, file))
        return false;
    if (out_rate)
        *out_rate = a->sample_rate;
    return true;
}

void pcm_aiff_close(pcm_aiff_t *a)
{
    if (a)
        a->file = NULL;
}

static int32_t decode_sample(const uint8_t *p, unsigned bps, bool le)
{
    if (bps == 8u)
        return (int32_t)((int8_t)p[0]) << 24;
    if (bps == 16u) {
        int16_t v = le ? (int16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8))
                       : (int16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
        return (int32_t)v << 16;
    }
    if (bps == 24u) {
        uint32_t v = le ? ((uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16))
                        : (((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | (uint32_t)p[2]);
        return (int32_t)(v << 8);
    }
    uint32_t v = le ? ((uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24))
                    : rd_be32(p);
    return (int32_t)v;
}

unsigned pcm_aiff_read_s32(pcm_aiff_t *a, int32_t *out_lr, unsigned want_frames)
{
    if (!a || !a->file || !out_lr || want_frames == 0 || a->cur_frame >= a->total_frames)
        return 0;
    uint64_t rem = a->total_frames - a->cur_frame;
    if ((uint64_t)want_frames > rem)
        want_frames = (unsigned)rem;

    unsigned bps_bytes = a->bits_per_sample / 8u;
    unsigned frame_bytes = bps_bytes * a->channels;
    uint8_t raw[512 * 8];
    unsigned done = 0;

    while (done < want_frames) {
        unsigned chunk = want_frames - done;
        if (chunk > 512u)
            chunk = 512u;
        size_t got = fread(raw, frame_bytes, chunk, a->file);
        if (got == 0)
            break;
        for (size_t i = 0; i < got; ++i) {
            const uint8_t *fp = raw + i * frame_bytes;
            int32_t l = decode_sample(fp, a->bits_per_sample, a->little_endian);
            int32_t r = a->channels == 2u
                ? decode_sample(fp + bps_bytes, a->bits_per_sample, a->little_endian)
                : l;
            out_lr[(size_t)(done + i) * 2u + 0u] = l;
            out_lr[(size_t)(done + i) * 2u + 1u] = r;
        }
        done += (unsigned)got;
        a->cur_frame += got;
    }
    return done;
}

bool pcm_aiff_seek_frame(pcm_aiff_t *a, uint64_t target_sample)
{
    if (!a || !a->file || target_sample >= a->total_frames)
        return false;
    uint64_t frame_bytes = (uint64_t)(a->bits_per_sample / 8u) * (uint64_t)a->channels;
    long off = a->data_start + (long)(target_sample * frame_bytes);
    if (fseeko(a->file, off, SEEK_SET) != 0)
        return false;
    a->cur_frame = target_sample;
    return true;
}

unsigned pcm_aiff_duration(const char *path, unsigned *out_rate, unsigned *out_bits, unsigned *out_kbps)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return 0;
    pcm_aiff_t a;
    if (!pcm_aiff_open(&a, f, NULL)) {
        fclose(f);
        return 0;
    }
    fclose(f);
    if (out_rate)
        *out_rate = a.sample_rate;
    if (out_bits)
        *out_bits = a.bits_per_sample;
    if (out_kbps)
        *out_kbps = (a.sample_rate * a.channels * a.bits_per_sample) / 1000u;
    if (a.sample_rate == 0 || a.total_frames == 0)
        return 0;
    return (unsigned)((a.total_frames + a.sample_rate - 1u) / a.sample_rate);
}
