#include "gain.h"

#include <math.h>

enum { GAIN_FRACTION = 16, RAMP_FRACTION = 10, UNITY_GAIN = 1 << GAIN_FRACTION };

int32_t music_volume_gain(unsigned percent)
{
    return music_volume_gain_rg(percent, 0.0f, 0.0f);
}

int32_t music_volume_gain_rg(unsigned percent, float rg_gain_db, float rg_peak)
{
    if (percent == 0)
        return 0;
    if (percent > 100)
        percent = 100;
    float db = -72.0f + 62.0f * sqrtf((percent - 1) / 99.0f);
    if (rg_gain_db > 12.0f)
        rg_gain_db = 12.0f;
    if (rg_gain_db < -24.0f)
        rg_gain_db = -24.0f;
    if (rg_peak > 0.001f) {
        float max_safe = -20.0f * log10f(rg_peak);
        if (rg_gain_db > max_safe)
            rg_gain_db = max_safe;
    }
    db += rg_gain_db;
    if (db > -0.5f)
        db = -0.5f;
    return (int32_t)lroundf(UNITY_GAIN * powf(10.0f, db / 20.0f));
}

void music_gain_target(music_gain_t *gain, int32_t target, unsigned frames)
{
    int32_t scaled = target << RAMP_FRACTION;
    if (scaled == gain->target && gain->remaining <= frames)
        return;
    gain->target = scaled;
    gain->remaining = frames;
    gain->step = (scaled - gain->current) / (int32_t)frames;
}

static int32_t scale_sample(int32_t sample, int32_t gain, unsigned shift)
{
    int64_t scaled = (int64_t)sample * gain;
    uint64_t magnitude = (uint64_t)(scaled < 0 ? -scaled : scaled);
    uint64_t rounding = UINT64_C(1) << (shift - 1);
    int32_t rounded = (int32_t)((magnitude + rounding) >> shift);
    return scaled < 0 ? -rounded : rounded;
}

void music_gain_apply(music_gain_t *gain, const int32_t *stereo, void *output,
                      size_t frames, unsigned bits)
{
    unsigned shift = GAIN_FRACTION + 32 - bits;
    int32_t *words = output;
    int16_t *halfwords = output;
    for (size_t i = 0; i < frames; ++i) {
        /* The first sample uses the gain at the end of the preceding block. */
        int32_t level = gain->current >> RAMP_FRACTION;
        int32_t left = scale_sample(stereo[2 * i], level, shift);
        int32_t right = scale_sample(stereo[2 * i + 1], level, shift);
        if (bits == 24) {
            words[2 * i] = left;
            words[2 * i + 1] = right;
        } else {
            halfwords[2 * i] = (int16_t)left;
            halfwords[2 * i + 1] = (int16_t)right;
        }
        if (gain->remaining && --gain->remaining)
            gain->current += gain->step;
        else
            gain->current = gain->target;
    }
}
