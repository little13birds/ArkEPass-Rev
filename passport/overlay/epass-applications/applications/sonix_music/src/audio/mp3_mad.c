#include "mp3_mad.h"

#include <limits.h>
#include <stddef.h>
#include <string.h>

static inline int32_t mad_fixed_to_s32(mad_fixed_t sample)
{
    if (sample >= MAD_F_ONE)
        return INT32_MAX;
    if (sample <= -MAD_F_ONE)
        return INT32_MIN;
    return (int32_t)(sample << 3);
}

static long skip_id3v2(FILE *f)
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
        if (hdr[5] & 0x10u)
            next += 10L;
        if (next <= pos)
            break;
        pos = next;
    }
    fseeko(f, pos, SEEK_SET);
    return pos;
}

static bool refill_input(mp3_mad_t *m)
{
    if (m->eof)
        return false;
    size_t keep = 0;
    if (m->stream.next_frame && m->stream.bufend > m->stream.next_frame) {
        keep = (size_t)(m->stream.bufend - m->stream.next_frame);
        if (keep > MAD_IN_BUF_BYTES)
            keep = 0;
        if (keep > 0)
            memmove(m->in_buf, m->stream.next_frame, keep);
    }
    size_t space = MAD_IN_BUF_BYTES - keep;
    size_t got = space > 0 ? fread(m->in_buf + keep, 1, space, m->file) : 0;
    if (got == 0) {
        m->eof = true;
        if (keep == 0)
            return false;
        memset(m->in_buf + keep, 0, MAD_BUFFER_GUARD);
        m->in_len = keep + MAD_BUFFER_GUARD;
    } else {
        m->in_len = keep + got;
    }
    mad_stream_buffer(&m->stream, m->in_buf, (unsigned long)m->in_len);
    return true;
}

static bool decode_next_frame(mp3_mad_t *m)
{
    for (;;) {
        if (m->stream.buffer == NULL || m->stream.error == MAD_ERROR_BUFLEN) {
            if (!refill_input(m))
                return false;
        }
        if (mad_frame_decode(&m->frame, &m->stream) == 0)
            return true;
        if (m->stream.error == MAD_ERROR_BUFLEN) {
            if (m->eof)
                return false;
            continue;
        }
        if (MAD_RECOVERABLE(m->stream.error))
            continue;
        return false;
    }
}

static void parse_xing_header(mp3_mad_t *m)
{
    if (!m->stream.this_frame || !m->stream.next_frame)
        return;
    ptrdiff_t flen = m->stream.next_frame - m->stream.this_frame;
    if (flen < 48)
        return;
    const uint8_t *p = m->stream.this_frame;
    unsigned off = (m->frame.header.flags & MAD_FLAG_LSF_EXT)
        ? (m->frame.header.mode == MAD_MODE_SINGLE_CHANNEL ? 13u : 21u)
        : (m->frame.header.mode == MAD_MODE_SINGLE_CHANNEL ? 21u : 36u);
    if ((ptrdiff_t)(off + 8u) > flen)
        return;
    const uint8_t *tag = p + off;
    if (memcmp(tag, "Xing", 4) != 0 && memcmp(tag, "Info", 4) != 0)
        return;

    uint32_t flags = ((uint32_t)tag[4] << 24) | ((uint32_t)tag[5] << 16) |
                     ((uint32_t)tag[6] << 8) | (uint32_t)tag[7];
    const uint8_t *cur = tag + 8;
    const uint8_t *end = p + flen;
    if (flags & 0x01u) {
        if (cur + 4 <= end) {
            m->total_frames = ((uint32_t)cur[0] << 24) | ((uint32_t)cur[1] << 16) |
                              ((uint32_t)cur[2] << 8) | (uint32_t)cur[3];
        }
        cur += 4;
    }
    if (flags & 0x02u)
        cur += 4;
    if (flags & 0x04u) {
        if (cur + 100 <= end) {
            memcpy(m->toc, cur, 100);
            m->has_toc = true;
        }
    }
    /* Skip the silent Xing/Info metadata frame itself */
    m->audio_start = (long)(m->stream.next_frame - m->in_buf) +
                     (ftell(m->file) - (long)m->in_len);
    if (m->audio_start < 0)
        m->audio_start = 0;
}

static void synth_to_pcm_buf(mp3_mad_t *m)
{
    mad_synth_frame(&m->synth, &m->frame);
    unsigned n = m->synth.pcm.length;
    if (n > MAD_MAX_FRAME_SAMPLES)
        n = MAD_MAX_FRAME_SAMPLES;
    unsigned ch = m->synth.pcm.channels;
    const mad_fixed_t *left = m->synth.pcm.samples[0];
    const mad_fixed_t *right = ch > 1 ? m->synth.pcm.samples[1] : left;
    for (unsigned i = 0; i < n; ++i) {
        m->pcm_buf[2u * i + 0u] = mad_fixed_to_s32(left[i]);
        m->pcm_buf[2u * i + 1u] = mad_fixed_to_s32(right[i]);
    }
    m->pcm_off = 0;
    m->pcm_len = n;
}

bool mp3_mad_open(mp3_mad_t *m, FILE *file, unsigned *out_rate)
{
    if (!m || !file)
        return false;
    memset(m, 0, sizeof(*m));
    m->file = file;
    if (fseeko(file, 0, SEEK_END) == 0)
        m->file_size = (long)ftello(file);
    m->audio_start = skip_id3v2(file);

    mad_stream_init(&m->stream);
    mad_frame_init(&m->frame);
    mad_synth_init(&m->synth);
    m->mad_init = true;

    if (!decode_next_frame(m)) {
        mp3_mad_close(m);
        return false;
    }

    m->sample_rate = m->frame.header.samplerate;
    m->channels = MAD_NCHANNELS(&m->frame.header);
    m->frame_samples = (unsigned)(32u * MAD_NSBSAMPLES(&m->frame.header));

    long first_start = m->audio_start;
    parse_xing_header(m);
    if (m->audio_start != first_start) {
        /* First frame was Xing/Info metadata; decode first real audio frame */
        if (!decode_next_frame(m)) {
            mp3_mad_close(m);
            return false;
        }
        m->sample_rate = m->frame.header.samplerate;
        m->channels = MAD_NCHANNELS(&m->frame.header);
        m->frame_samples = (unsigned)(32u * MAD_NSBSAMPLES(&m->frame.header));
    }
    synth_to_pcm_buf(m);
    if (out_rate)
        *out_rate = m->sample_rate;
    return m->sample_rate > 0;
}

void mp3_mad_close(mp3_mad_t *m)
{
    if (!m)
        return;
    if (m->mad_init) {
        mad_synth_finish(&m->synth);
        mad_frame_finish(&m->frame);
        mad_stream_finish(&m->stream);
        m->mad_init = false;
    }
    m->file = NULL;
}

unsigned mp3_mad_read_s32(mp3_mad_t *m, int32_t *out_lr, unsigned want_frames)
{
    if (!m || !out_lr || want_frames == 0)
        return 0;
    unsigned written = 0;
    while (written < want_frames) {
        if (m->pcm_off < m->pcm_len) {
            unsigned avail = m->pcm_len - m->pcm_off;
            unsigned take = want_frames - written;
            if (take > avail)
                take = avail;
            memcpy(out_lr + (size_t)written * 2u,
                   m->pcm_buf + (size_t)m->pcm_off * 2u,
                   (size_t)take * 2u * sizeof(int32_t));
            m->pcm_off += take;
            written += take;
        } else {
            if (!decode_next_frame(m))
                break;
            synth_to_pcm_buf(m);
        }
    }
    return written;
}

bool mp3_mad_seek_frame(mp3_mad_t *m, uint64_t target_sample)
{
    if (!m || !m->file || m->file_size <= m->audio_start || m->sample_rate == 0)
        return false;

    long audio_bytes = m->file_size - m->audio_start;
    long byte_off = m->audio_start;
    if (target_sample > 0 && m->frame_samples > 0) {
        if (m->has_toc && m->total_frames > 0) {
            uint64_t total_samples = (uint64_t)m->total_frames * (uint64_t)m->frame_samples;
            unsigned pct = (unsigned)((target_sample * 100u) / (total_samples > 0 ? total_samples : 1u));
            if (pct > 99u)
                pct = 99u;
            byte_off = m->audio_start + (long)(((uint64_t)audio_bytes * m->toc[pct]) / 256u);
        } else if (m->frame.header.bitrate > 0) {
            uint64_t est = (target_sample * (uint64_t)(m->frame.header.bitrate / 8u)) / m->sample_rate;
            if ((long)est < audio_bytes)
                byte_off = m->audio_start + (long)est;
            else
                byte_off = m->file_size - 4096;
        }
    }
    if (byte_off < m->audio_start)
        byte_off = m->audio_start;

    if (fseeko(m->file, byte_off, SEEK_SET) != 0)
        return false;

    mad_synth_finish(&m->synth);
    mad_frame_finish(&m->frame);
    mad_stream_finish(&m->stream);
    mad_stream_init(&m->stream);
    mad_frame_init(&m->frame);
    mad_synth_init(&m->synth);
    m->eof = false;
    m->in_len = 0;
    m->pcm_off = 0;
    m->pcm_len = 0;

    /* Decode and discard 1 frame for bit-reservoir/IMDCT overlap warm-up */
    if (decode_next_frame(m))
        mad_synth_frame(&m->synth, &m->frame);
    return true;
}
