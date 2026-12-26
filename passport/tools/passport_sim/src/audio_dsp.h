#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace sim_audio {

/* Lock-free single-producer / single-consumer audio frame ring buffer.
 * Always writes and reads whole frames so L/R stereo alignment can never drift.
 * Only reset() requires producer and consumer to be quiescent. */
class AudioSpscRing {
public:
    void reset(size_t min_frames, uint16_t channels)
    {
        ch_ = channels ? channels : 2u;
        size_t cap = 1;
        while (cap < min_frames) cap <<= 1;
        cap_ = cap;
        mask_ = cap - 1;
        buf_.assign(cap * ch_, 0);
        head_.store(0, std::memory_order_relaxed);
        tail_.store(0, std::memory_order_relaxed);
        dropped_.store(0, std::memory_order_relaxed);
    }

    size_t capacity_frames() const { return cap_; }
    uint16_t channels() const { return ch_; }

    size_t available_frames() const
    {
        size_t h = head_.load(std::memory_order_acquire);
        size_t t = tail_.load(std::memory_order_acquire);
        return (h >= t) ? (h - t) : 0;
    }

    size_t free_frames() const
    {
        size_t h = head_.load(std::memory_order_acquire);
        size_t t = tail_.load(std::memory_order_acquire);
        size_t used = (h >= t) ? (h - t) : 0;
        return (used < cap_) ? (cap_ - used) : 0;
    }

    float fill_ratio() const
    {
        if (cap_ == 0) return 0.0f;
        return std::clamp(static_cast<float>(available_frames()) / static_cast<float>(cap_), 0.0f, 1.0f);
    }

    size_t push_frames(const int16_t *src, size_t frames)
    {
        if (!src || !frames || cap_ == 0) return 0;
        const size_t h = head_.load(std::memory_order_relaxed);
        const size_t t = tail_.load(std::memory_order_acquire);
        const size_t used = h - t;
        const size_t free_f = (used < cap_) ? (cap_ - used) : 0;
        const size_t take = std::min(frames, free_f);
        if (take < frames)
            dropped_.fetch_add(frames - take, std::memory_order_relaxed);
        if (take == 0) return 0;

        const size_t idx = h & mask_;
        const size_t first = std::min(take, cap_ - idx);
        std::memcpy(buf_.data() + idx * ch_, src, first * ch_ * sizeof(int16_t));
        if (take > first) {
            std::memcpy(buf_.data(), src + first * ch_, (take - first) * ch_ * sizeof(int16_t));
        }
        head_.store(h + take, std::memory_order_release);
        return take;
    }

    size_t pop_frames(int16_t *dst, size_t frames)
    {
        if (!dst || !frames || cap_ == 0) return 0;
        const size_t t = tail_.load(std::memory_order_relaxed);
        const size_t h = head_.load(std::memory_order_acquire);
        const size_t avail = (h >= t) ? (h - t) : 0;
        const size_t take = std::min(frames, avail);
        if (take == 0) return 0;

        const size_t idx = t & mask_;
        const size_t first = std::min(take, cap_ - idx);
        std::memcpy(dst, buf_.data() + idx * ch_, first * ch_ * sizeof(int16_t));
        if (take > first) {
            std::memcpy(dst + first * ch_, buf_.data(), (take - first) * ch_ * sizeof(int16_t));
        }
        tail_.store(t + take, std::memory_order_release);
        return take;
    }

    uint64_t dropped_frames() const { return dropped_.load(std::memory_order_relaxed); }

private:
    std::vector<int16_t> buf_;
    size_t cap_ = 0;
    size_t mask_ = 0;
    uint16_t ch_ = 2;
    alignas(64) std::atomic<size_t> head_{0};
    alignas(64) std::atomic<size_t> tail_{0};
    std::atomic<uint64_t> dropped_{0};
};

inline int16_t read_sample_s16(const uint8_t *p, uint16_t bits)
{
    if (bits == 24u) {
        /* ALSA S24_LE: signed 24-bit in low 3 bytes of 32-bit LE word */
        int32_t v = 0;
        std::memcpy(&v, p, 4);
        /* Sign-extend from 24 bits if high byte wasn't already sign-extended */
        if ((v & 0xFF000000) == 0 && (v & 0x00800000) != 0)
            v |= static_cast<int32_t>(0xFF000000u);
        int32_t s = v >> 8;
        if (s > 32767) s = 32767;
        if (s < -32768) s = -32768;
        return static_cast<int16_t>(s);
    }
    if (bits == 32u) {
        int32_t v = 0;
        std::memcpy(&v, p, 4);
        int32_t s = v >> 16;
        if (s > 32767) s = 32767;
        if (s < -32768) s = -32768;
        return static_cast<int16_t>(s);
    }
    int16_t v = 0;
    std::memcpy(&v, p, 2);
    return v;
}

inline size_t sample_container_bytes(uint16_t bits)
{
    return (bits == 24u || bits == 32u) ? 4u : 2u;
}

/* Converts raw interleaved S16_LE / S24_LE / S32_LE (1..2ch) to S16_LE out_ch. */
inline void convert_pcm_to_s16(const uint8_t *src, size_t frames,
                               uint16_t in_ch, uint16_t bits,
                               int16_t *dst, uint16_t out_ch)
{
    const size_t sb = sample_container_bytes(bits);
    const size_t fb = sb * in_ch;
    for (size_t i = 0; i < frames; ++i) {
        const uint8_t *f = src + i * fb;
        int16_t l = read_sample_s16(f, bits);
        int16_t r = (in_ch >= 2u) ? read_sample_s16(f + sb, bits) : l;
        if (out_ch == 1u) {
            int32_t m = (static_cast<int32_t>(l) + static_cast<int32_t>(r)) / 2;
            dst[i] = static_cast<int16_t>(m);
        } else {
            dst[i * out_ch + 0] = l;
            dst[i * out_ch + 1] = r;
            for (uint16_t c = 2; c < out_ch; ++c) dst[i * out_ch + c] = 0;
        }
    }
}

/* Stateful linear resampler for S16_LE frames (1..2ch). */
class LinearResampler {
public:
    void reset(uint32_t in_rate, uint32_t out_rate, uint16_t channels)
    {
        in_rate_ = in_rate ? in_rate : 48000u;
        out_rate_ = out_rate ? out_rate : 48000u;
        ch_ = channels ? channels : 2u;
        pos_ = 0.0;
        has_prev_ = false;
        prev_[0] = prev_[1] = 0.0f;
    }

    size_t process(const int16_t *in, size_t in_frames, std::vector<int16_t> &out)
    {
        out.clear();
        if (!in || !in_frames) return 0;
        if (in_rate_ == out_rate_) {
            out.assign(in, in + in_frames * ch_);
            return in_frames;
        }
        const double step = static_cast<double>(in_rate_) / static_cast<double>(out_rate_);
        const size_t est = static_cast<size_t>(
            static_cast<double>(in_frames) * out_rate_ / in_rate_) + 4;
        out.reserve(est * ch_);

        auto get_s = [&](int64_t idx, uint16_t c) -> float {
            if (idx < 0) return has_prev_ ? prev_[c] : static_cast<float>(in[c]);
            return static_cast<float>(in[static_cast<size_t>(idx) * ch_ + c]);
        };

        while (pos_ < static_cast<double>(in_frames)) {
            int64_t i0 = static_cast<int64_t>(pos_);
            if (pos_ < 0.0) i0 = -1;
            int64_t i1 = i0 + 1;
            if (i1 >= static_cast<int64_t>(in_frames)) break;
            float frac = static_cast<float>(pos_ - static_cast<double>(i0));
            for (uint16_t c = 0; c < ch_; ++c) {
                float a = get_s(i0, c);
                float b = get_s(i1, c);
                int32_t s = static_cast<int32_t>(a + (b - a) * frac);
                if (s > 32767) s = 32767;
                if (s < -32768) s = -32768;
                out.push_back(static_cast<int16_t>(s));
            }
            pos_ += step;
        }

        prev_[0] = static_cast<float>(in[(in_frames - 1) * ch_ + 0]);
        prev_[1] = (ch_ > 1) ? static_cast<float>(in[(in_frames - 1) * ch_ + 1]) : prev_[0];
        has_prev_ = true;
        pos_ -= static_cast<double>(in_frames);
        return out.size() / ch_;
    }

private:
    uint32_t in_rate_ = 48000u;
    uint32_t out_rate_ = 48000u;
    uint16_t ch_ = 2u;
    double pos_ = 0.0;
    bool has_prev_ = false;
    float prev_[2]{};
};

} // namespace sim_audio
