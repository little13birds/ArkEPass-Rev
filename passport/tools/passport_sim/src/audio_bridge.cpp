#define MINIAUDIO_IMPLEMENTATION
#include <miniaudio.h>

#include "audio_bridge.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace {
constexpr size_t kRingMinFrames = 32768; /* ~682 ms @ 48 kHz */
constexpr double kTwoPi = 6.283185307179586;
constexpr uint32_t kCbScratchFrames = 2048;
} // namespace

AudioBridge::AudioBridge()
{
    dev_id_stride_ = sizeof(ma_device_id);
    {
        std::lock_guard<std::mutex> lock(dev_mu_);
        ensure_context_locked();
        pb_ring_.reset(kRingMinFrames, 2u);
        pb_resamp_.reset(48000u, 48000u, 2u);
    }
    refresh_devices();
}

AudioBridge::~AudioBridge()
{
    stop();
    std::lock_guard<std::mutex> lock(dev_mu_);
    if (ctx_) {
        auto *c = static_cast<ma_context *>(ctx_);
        ma_context_uninit(c);
        delete c;
        ctx_ = nullptr;
    }
}

void AudioBridge::set_error(const std::string &msg)
{
    std::lock_guard<std::mutex> lock(err_mu_);
    last_error_ = msg;
    if (!msg.empty())
        std::fprintf(stderr, "AudioBridge: %s\n", msg.c_str());
}

std::string AudioBridge::last_error() const
{
    std::lock_guard<std::mutex> lock(err_mu_);
    return last_error_;
}

void AudioBridge::ensure_context_locked()
{
    if (ctx_) return;
    auto *c = new ma_context{};
    ma_result rc = ma_context_init(nullptr, 0, nullptr, c);
    if (rc == MA_SUCCESS) {
        ctx_ = c;
    } else {
        delete c;
        set_error(std::string("ma_context_init failed: ") + ma_result_description(rc));
    }
}

void AudioBridge::refresh_devices()
{
    std::lock_guard<std::mutex> lock(dev_mu_);
    ensure_context_locked();
    pb_devs_.clear();
    cap_devs_.clear();
    pb_ids_.clear();
    cap_ids_.clear();
    if (!ctx_) return;

    auto *c = static_cast<ma_context *>(ctx_);
    ma_device_info *pPlayback = nullptr;
    ma_uint32 playbackCount = 0;
    ma_device_info *pCapture = nullptr;
    ma_uint32 captureCount = 0;
    ma_result rc = ma_context_get_devices(c, &pPlayback, &playbackCount, &pCapture, &captureCount);
    if (rc != MA_SUCCESS) {
        set_error(std::string("get_devices failed: ") + ma_result_description(rc));
        return;
    }

    pb_devs_.reserve(playbackCount);
    pb_ids_.resize(static_cast<size_t>(playbackCount) * sizeof(ma_device_id));
    int cur_pb = pb_idx_.load(std::memory_order_relaxed);
    for (ma_uint32 i = 0; i < playbackCount; ++i) {
        pb_devs_.push_back({ pPlayback[i].name, pPlayback[i].isDefault != 0 });
        std::memcpy(pb_ids_.data() + static_cast<size_t>(i) * sizeof(ma_device_id),
                    &pPlayback[i].id, sizeof(ma_device_id));
        if (cur_pb < 0 && pPlayback[i].isDefault)
            cur_pb = static_cast<int>(i);
    }
    pb_idx_.store(cur_pb, std::memory_order_relaxed);

    cap_devs_.reserve(captureCount);
    cap_ids_.resize(static_cast<size_t>(captureCount) * sizeof(ma_device_id));
    int cur_cap = cap_idx_.load(std::memory_order_relaxed);
    for (ma_uint32 i = 0; i < captureCount; ++i) {
        cap_devs_.push_back({ pCapture[i].name, pCapture[i].isDefault != 0 });
        std::memcpy(cap_ids_.data() + static_cast<size_t>(i) * sizeof(ma_device_id),
                    &pCapture[i].id, sizeof(ma_device_id));
        if (cur_cap < 0 && pCapture[i].isDefault)
            cur_cap = static_cast<int>(i);
    }
    cap_idx_.store(cur_cap, std::memory_order_relaxed);
}

std::vector<AudioDeviceInfo> AudioBridge::playback_devices() const
{
    std::lock_guard<std::mutex> lock(dev_mu_);
    return pb_devs_;
}

std::vector<AudioDeviceInfo> AudioBridge::capture_devices() const
{
    std::lock_guard<std::mutex> lock(dev_mu_);
    return cap_devs_;
}

void AudioBridge::playback_cb(void *raw_dev, void *out, const void *in, uint32_t frames)
{
    (void)in;
    auto *dev = static_cast<ma_device *>(raw_dev);
    auto *self = static_cast<AudioBridge *>(dev->pUserData);
    auto *dst = static_cast<int16_t *>(out);
    const uint16_t ch = self->pb_dev_ch_.load(std::memory_order_relaxed);
    const uint32_t rate = self->pb_dev_rate_.load(std::memory_order_relaxed);
    const float vol = self->out_mute_.load(std::memory_order_relaxed)
                      ? 0.0f : self->volume_.load(std::memory_order_relaxed);

    if (self->test_tone_.load(std::memory_order_relaxed)) {
        const double step = kTwoPi * 440.0 / static_cast<double>(rate ? rate : 48000u);
        for (uint32_t i = 0; i < frames; ++i) {
            int16_t s = static_cast<int16_t>(std::sin(self->tone_phase_) * 12000.0f * vol);
            self->tone_phase_ += step;
            if (self->tone_phase_ >= kTwoPi) self->tone_phase_ -= kTwoPi;
            for (uint16_t c = 0; c < ch; ++c)
                dst[i * ch + c] = s;
        }
        return;
    }

    const size_t got = self->pb_ring_.pop_frames(dst, frames);
    const size_t samples = got * ch;
    for (size_t i = 0; i < samples; ++i) {
        int32_t s = static_cast<int32_t>(dst[i] * vol);
        if (s > 32767) s = 32767;
        if (s < -32768) s = -32768;
        dst[i] = static_cast<int16_t>(s);
    }
    if (got < frames) {
        std::memset(dst + samples, 0, (frames - got) * ch * sizeof(int16_t));
        if (got == 0 && self->pb_ring_.capacity_frames() > 0)
            self->underruns_.fetch_add(1, std::memory_order_relaxed);
    }
    self->frames_played_.fetch_add(got, std::memory_order_relaxed);
}

void AudioBridge::capture_cb(void *raw_dev, void *out, const void *in, uint32_t frames)
{
    (void)out;
    if (!in || !frames) return;
    auto *dev = static_cast<ma_device *>(raw_dev);
    auto *self = static_cast<AudioBridge *>(dev->pUserData);
    const auto *src = static_cast<const int16_t *>(in);
    const uint16_t ch = self->cap_dev_ch_.load(std::memory_order_relaxed);
    const size_t total = static_cast<size_t>(frames) * ch;

    if (self->cap_mute_.load(std::memory_order_relaxed)) {
        self->mic_level_.store(0.0f, std::memory_order_relaxed);
        if (self->on_capture) {
            int16_t zeros[kCbScratchFrames]{};
            const size_t max_f = std::max<size_t>(1, kCbScratchFrames / std::max<uint16_t>(1, ch));
            size_t rem = frames;
            while (rem > 0) {
                size_t n = std::min(rem, max_f);
                self->on_capture(zeros, n);
                rem -= n;
            }
        }
        return;
    }

    double sum_sq = 0.0;
    for (size_t i = 0; i < total; ++i) {
        double v = static_cast<double>(src[i]) / 32768.0;
        sum_sq += v * v;
    }
    float rms = static_cast<float>(std::sqrt(sum_sq / static_cast<double>(std::max<size_t>(1, total))));
    self->mic_level_.store(std::clamp(rms * 3.0f, 0.0f, 1.0f), std::memory_order_relaxed);

    if (self->on_capture)
        self->on_capture(src, frames);
}

bool AudioBridge::open_pb_device(int device_idx, uint32_t dev_rate, uint16_t dev_ch,
                                 void **out_dev, int *out_rc)
{
    ma_device_config cfg = ma_device_config_init(ma_device_type_playback);
    std::lock_guard<std::mutex> dlock(dev_mu_);
    ensure_context_locked();
    if (!ctx_) {
        if (out_rc) *out_rc = MA_ERROR;
        return false;
    }
    if (device_idx >= 0 && static_cast<size_t>(device_idx) < pb_devs_.size()) {
        cfg.playback.pDeviceID = reinterpret_cast<const ma_device_id *>(
            pb_ids_.data() + static_cast<size_t>(device_idx) * dev_id_stride_);
    }
    cfg.playback.format = ma_format_s16;
    cfg.playback.channels = dev_ch;
    cfg.sampleRate = dev_rate;
    cfg.dataCallback = reinterpret_cast<ma_device_data_proc>(AudioBridge::playback_cb);
    cfg.pUserData = this;

    auto *dev = new ma_device{};
    ma_result rc = ma_device_init(static_cast<ma_context *>(ctx_), &cfg, dev);
    if (rc != MA_SUCCESS) {
        delete dev;
        if (out_rc) *out_rc = static_cast<int>(rc);
        return false;
    }
    rc = ma_device_start(dev);
    if (rc != MA_SUCCESS) {
        ma_device_uninit(dev);
        delete dev;
        if (out_rc) *out_rc = static_cast<int>(rc);
        return false;
    }
    *out_dev = dev;
    if (out_rc) *out_rc = MA_SUCCESS;
    return true;
}

bool AudioBridge::open_cap_device(int device_idx, uint32_t dev_rate, uint16_t dev_ch,
                                  void **out_dev, int *out_rc)
{
    ma_device_config cfg = ma_device_config_init(ma_device_type_capture);
    std::lock_guard<std::mutex> dlock(dev_mu_);
    ensure_context_locked();
    if (!ctx_) {
        if (out_rc) *out_rc = MA_ERROR;
        return false;
    }
    if (device_idx >= 0 && static_cast<size_t>(device_idx) < cap_devs_.size()) {
        cfg.capture.pDeviceID = reinterpret_cast<const ma_device_id *>(
            cap_ids_.data() + static_cast<size_t>(device_idx) * dev_id_stride_);
    }
    cfg.capture.format = ma_format_s16;
    cfg.capture.channels = dev_ch;
    cfg.sampleRate = dev_rate;
    cfg.dataCallback = reinterpret_cast<ma_device_data_proc>(AudioBridge::capture_cb);
    cfg.pUserData = this;

    auto *dev = new ma_device{};
    ma_result rc = ma_device_init(static_cast<ma_context *>(ctx_), &cfg, dev);
    if (rc != MA_SUCCESS) {
        delete dev;
        if (out_rc) *out_rc = static_cast<int>(rc);
        return false;
    }
    rc = ma_device_start(dev);
    if (rc != MA_SUCCESS) {
        ma_device_uninit(dev);
        delete dev;
        if (out_rc) *out_rc = static_cast<int>(rc);
        return false;
    }
    *out_dev = dev;
    if (out_rc) *out_rc = MA_SUCCESS;
    return true;
}

bool AudioBridge::start(uint32_t sample_rate, uint16_t channels, uint16_t bits)
{
    return start_playback(pb_idx_.load(std::memory_order_relaxed), sample_rate, channels, bits, false);
}

bool AudioBridge::start_playback(int device_idx, uint32_t sample_rate,
                                 uint16_t channels, uint16_t bits, bool force_reopen)
{
    std::lock_guard<std::mutex> life(pb_life_mu_);
    const uint32_t req_rate = sample_rate ? sample_rate : 48000u;
    const uint16_t req_ch = (channels == 1u || channels == 2u) ? channels : 2u;
    const uint16_t req_bits = (bits == 24u || bits == 32u) ? bits : 16u;

    /* Fast path: update guest format/bits without tearing down WASAPI */
    if (!force_reopen && pb_running_.load(std::memory_order_relaxed) &&
        pb_idx_.load(std::memory_order_relaxed) == device_idx) {
        std::lock_guard<std::mutex> prod(pb_prod_mu_);
        pb_guest_rate_.store(req_rate, std::memory_order_relaxed);
        pb_guest_ch_.store(req_ch, std::memory_order_relaxed);
        pb_guest_bits_.store(req_bits, std::memory_order_relaxed);
        pb_resamp_.reset(req_rate, pb_dev_rate_.load(std::memory_order_relaxed),
                         pb_dev_ch_.load(std::memory_order_relaxed));
        return true;
    }

    if (pb_dev_) {
        auto *dev = static_cast<ma_device *>(pb_dev_);
        ma_device_uninit(dev);
        delete dev;
        pb_dev_ = nullptr;
    }
    pb_running_.store(false, std::memory_order_release);

    /* Attempt exact format first, then 48k/2ch fallback, then system default 48k/2ch */
    struct TryCfg { int idx; uint32_t rate; uint16_t ch; };
    const TryCfg tries[] = {
        { device_idx, req_rate, req_ch },
        { device_idx, 48000u, 2u },
        { -1, 48000u, 2u },
    };

    int rc = MA_ERROR;
    void *new_dev = nullptr;
    uint32_t actual_rate = 48000u;
    uint16_t actual_ch = 2u;
    int used_idx = device_idx;

    for (const auto &t : tries) {
        if (open_pb_device(t.idx, t.rate, t.ch, &new_dev, &rc)) {
            actual_rate = t.rate;
            actual_ch = t.ch;
            used_idx = t.idx;
            break;
        }
    }

    if (!new_dev) {
        set_error(std::string("playback open failed (") + std::to_string(req_rate) + "Hz " +
                  std::to_string(req_ch) + "ch): " + ma_result_description(static_cast<ma_result>(rc)));
        return false;
    }

    {
        std::lock_guard<std::mutex> prod(pb_prod_mu_);
        pb_idx_.store(used_idx, std::memory_order_relaxed);
        pb_guest_rate_.store(req_rate, std::memory_order_relaxed);
        pb_guest_ch_.store(req_ch, std::memory_order_relaxed);
        pb_guest_bits_.store(req_bits, std::memory_order_relaxed);
        pb_dev_rate_.store(actual_rate, std::memory_order_relaxed);
        pb_dev_ch_.store(actual_ch, std::memory_order_relaxed);
        pb_ring_.reset(kRingMinFrames, actual_ch);
        pb_resamp_.reset(req_rate, actual_rate, actual_ch);
    }

    pb_dev_ = new_dev;
    pb_running_.store(true, std::memory_order_release);
    set_error("");
    return true;
}

bool AudioBridge::start_capture(int device_idx, uint32_t sample_rate,
                                uint16_t channels, uint16_t bits, bool force_reopen)
{
    (void)bits;
    std::lock_guard<std::mutex> life(cap_life_mu_);
    const uint32_t req_rate = sample_rate ? sample_rate : 48000u;
    const uint16_t req_ch = (channels == 1u || channels == 2u) ? channels : 2u;

    if (!force_reopen && cap_running_.load(std::memory_order_relaxed) &&
        cap_idx_.load(std::memory_order_relaxed) == device_idx &&
        cap_guest_rate_.load(std::memory_order_relaxed) == req_rate &&
        cap_guest_ch_.load(std::memory_order_relaxed) == req_ch) {
        return true;
    }

    if (cap_dev_) {
        auto *dev = static_cast<ma_device *>(cap_dev_);
        ma_device_uninit(dev);
        delete dev;
        cap_dev_ = nullptr;
    }
    cap_running_.store(false, std::memory_order_release);

    struct TryCfg { int idx; uint32_t rate; uint16_t ch; };
    const TryCfg tries[] = {
        { device_idx, req_rate, req_ch },
        { -1, req_rate, req_ch },
        { -1, 48000u, 2u },
    };

    int rc = MA_ERROR;
    void *new_dev = nullptr;
    uint16_t actual_ch = req_ch;
    int used_idx = device_idx;

    for (const auto &t : tries) {
        if (open_cap_device(t.idx, t.rate, t.ch, &new_dev, &rc)) {
            actual_ch = t.ch;
            used_idx = t.idx;
            break;
        }
    }

    if (!new_dev) {
        set_error(std::string("capture open failed (") + std::to_string(req_rate) + "Hz " +
                  std::to_string(req_ch) + "ch): " + ma_result_description(static_cast<ma_result>(rc)));
        return false;
    }

    cap_idx_.store(used_idx, std::memory_order_relaxed);
    cap_guest_rate_.store(req_rate, std::memory_order_relaxed);
    cap_guest_ch_.store(req_ch, std::memory_order_relaxed);
    cap_dev_ch_.store(actual_ch, std::memory_order_relaxed);
    cap_dev_ = new_dev;
    cap_running_.store(true, std::memory_order_release);
    return true;
}

void AudioBridge::stop_playback()
{
    std::lock_guard<std::mutex> life(pb_life_mu_);
    pb_running_.store(false, std::memory_order_release);
    if (pb_dev_) {
        auto *dev = static_cast<ma_device *>(pb_dev_);
        ma_device_uninit(dev);
        delete dev;
        pb_dev_ = nullptr;
    }
}

void AudioBridge::stop_capture()
{
    std::lock_guard<std::mutex> life(cap_life_mu_);
    cap_running_.store(false, std::memory_order_release);
    if (cap_dev_) {
        auto *dev = static_cast<ma_device *>(cap_dev_);
        ma_device_uninit(dev);
        delete dev;
        cap_dev_ = nullptr;
    }
    mic_level_.store(0.0f, std::memory_order_relaxed);
}

void AudioBridge::stop()
{
    stop_capture();
    stop_playback();
}

void AudioBridge::push_pcm_bytes(const uint8_t *data, size_t bytes,
                                 uint16_t channels, uint16_t bits)
{
    if (!data || !bytes || !pb_running_.load(std::memory_order_acquire)) return;
    std::lock_guard<std::mutex> prod(pb_prod_mu_);
    const uint16_t in_ch = channels ? channels : pb_guest_ch_.load(std::memory_order_relaxed);
    const uint16_t in_bits = bits ? bits : pb_guest_bits_.load(std::memory_order_relaxed);
    const uint16_t out_ch = pb_dev_ch_.load(std::memory_order_relaxed);
    const size_t fb = sim_audio::sample_container_bytes(in_bits) * in_ch;
    if (fb == 0) return;
    const size_t in_frames = bytes / fb;
    if (in_frames == 0) return;

    const int16_t *ready = nullptr;
    size_t ready_frames = 0;

    if (in_bits == 16u && in_ch == out_ch) {
        ready = reinterpret_cast<const int16_t *>(data);
        ready_frames = in_frames;
    } else {
        pb_conv_buf_.resize(in_frames * out_ch);
        sim_audio::convert_pcm_to_s16(data, in_frames, in_ch, in_bits,
                                      pb_conv_buf_.data(), out_ch);
        ready = pb_conv_buf_.data();
        ready_frames = in_frames;
    }

    if (pb_guest_rate_.load(std::memory_order_relaxed) != pb_dev_rate_.load(std::memory_order_relaxed)) {
        size_t n = pb_resamp_.process(ready, ready_frames, pb_resamp_buf_);
        ready = pb_resamp_buf_.data();
        ready_frames = n;
    }

    frames_pushed_.fetch_add(pb_ring_.push_frames(ready, ready_frames), std::memory_order_relaxed);
}

void AudioBridge::push_pcm_s16(const int16_t *samples, size_t frames)
{
    if (!samples || !frames) return;
    const uint16_t in_ch = pb_guest_ch_.load(std::memory_order_relaxed);
    push_pcm_bytes(reinterpret_cast<const uint8_t *>(samples),
                   frames * in_ch * sizeof(int16_t), in_ch, 16u);
}

void AudioBridge::set_test_tone(bool enabled) { test_tone_.store(enabled, std::memory_order_relaxed); }
void AudioBridge::set_output_mute(bool muted) { out_mute_.store(muted, std::memory_order_relaxed); }
void AudioBridge::set_capture_mute(bool muted) { cap_mute_.store(muted, std::memory_order_relaxed); }

void AudioBridge::set_volume(float vol)
{
    volume_.store(std::clamp(vol, 0.0f, 1.0f), std::memory_order_relaxed);
}
