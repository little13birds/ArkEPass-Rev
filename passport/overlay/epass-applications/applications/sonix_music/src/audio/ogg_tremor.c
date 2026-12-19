#include "ogg_tremor.h"

#include <string.h>

static size_t tremor_read_cb(void *ptr, size_t size, size_t nmemb, void *datasource)
{
    return fread(ptr, size, nmemb, (FILE *)datasource);
}

static int tremor_seek_cb(void *datasource, ogg_int64_t offset, int whence)
{
    return fseeko((FILE *)datasource, (off_t)offset, whence);
}

static long tremor_tell_cb(void *datasource)
{
    return (long)ftello((FILE *)datasource);
}

bool ogg_tremor_open(ogg_tremor_t *o, FILE *file, unsigned *out_rate)
{
    if (!o || !file)
        return false;
    memset(o, 0, sizeof(*o));
    o->file = file;
    fseeko(file, 0, SEEK_SET);

    ov_callbacks cb = {
        .read_func = tremor_read_cb,
        .seek_func = tremor_seek_cb,
        .close_func = NULL,
        .tell_func = tremor_tell_cb,
    };
    if (ov_open_callbacks(file, &o->vf, NULL, 0, cb) != 0)
        return false;

    vorbis_info *vi = ov_info(&o->vf, -1);
    if (!vi || vi->rate <= 0 || vi->channels <= 0) {
        ov_clear(&o->vf);
        return false;
    }
    o->sample_rate = (unsigned)vi->rate;
    o->channels = (unsigned)vi->channels;
    o->open = true;
    if (out_rate)
        *out_rate = o->sample_rate;
    return true;
}

void ogg_tremor_close(ogg_tremor_t *o)
{
    if (!o)
        return;
    if (o->open) {
        ov_clear(&o->vf);
        o->open = false;
    }
    o->file = NULL;
}

unsigned ogg_tremor_read_s32(ogg_tremor_t *o, int32_t *out_lr, unsigned want_frames)
{
    if (!o || !o->open || !out_lr || want_frames == 0)
        return 0;

    int16_t tmp[512 * 2];
    unsigned written = 0;
    unsigned ch = o->channels >= 2u ? 2u : 1u;
    int bitstream = 0;

    while (written < want_frames) {
        unsigned chunk = want_frames - written;
        if (chunk > 512u)
            chunk = 512u;
        long bytes = ov_read(&o->vf, (char *)tmp, (int)(chunk * ch * sizeof(int16_t)), &bitstream);
        if (bytes <= 0) {
            if (bytes == OV_HOLE)
                continue;
            break;
        }
        unsigned frames = (unsigned)bytes / (unsigned)(ch * sizeof(int16_t));
        if (frames == 0)
            break;
        if (ch == 2u) {
            for (unsigned i = 0; i < frames; ++i) {
                out_lr[(size_t)(written + i) * 2u + 0u] = (int32_t)tmp[2u * i + 0u] << 16;
                out_lr[(size_t)(written + i) * 2u + 1u] = (int32_t)tmp[2u * i + 1u] << 16;
            }
        } else {
            for (unsigned i = 0; i < frames; ++i) {
                int32_t s = (int32_t)tmp[i] << 16;
                out_lr[(size_t)(written + i) * 2u + 0u] = s;
                out_lr[(size_t)(written + i) * 2u + 1u] = s;
            }
        }
        written += frames;
    }
    return written;
}

bool ogg_tremor_seek_frame(ogg_tremor_t *o, uint64_t target_sample)
{
    if (!o || !o->open)
        return false;
    return ov_pcm_seek(&o->vf, (ogg_int64_t)target_sample) == 0;
}
