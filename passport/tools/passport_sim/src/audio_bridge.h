#pragma once

#include "audio_dsp.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

struct AudioDeviceInfo {
    std::string name;
    bool is_default = false;
};

/* Full-duplex Windows WASAPI audio bridge using miniaudio with:
 *   - Independent playback and capture device enumeration + hot-switching
 *   - Idempotent format reconfigure (avoids reopening WASAPI when unchanged)
 *   - S16_LE / S24_LE / S32_LE conversion + automatic 48k/2ch fallback resampler
 *   - Lock-free SPSC ring buffer & zero heap allocation in RT callbacks
 *   - Thread-safe lifecycle mutexes & diagnostic counters / error reporting */
class AudioBridge {
public:
    using CaptureCallback = std::function<void(const int16_t *samples, size_t frames)>;

    AudioBridge();
    ~AudioBridge();

    void refresh_devices();
    std::vector<AudioDeviceInfo> playback_devices() const;
    std::vector<AudioDeviceInfo> capture_devices() const;

    bool start(uint32_t sample_rate = 48000u, uint16_t channels = 2u, uint16_t bits = 16u);
    bool start_playback(int device_idx, uint32_t sample_rate = 48000u,
                        uint16_t channels = 2u, uint16_t bits = 16u,
                        bool force_reopen = false);
    bool start_capture(int device_idx, uint32_t sample_rate = 48000u,
                       uint16_t channels = 2u, uint16_t bits = 16u,
                       bool force_reopen = false);
    void stop_playback();
    void stop_capture();
    void stop();

    void push_pcm_bytes(const uint8_t *data, size_t bytes, uint16_t channels = 0, uint16_t bits = 0);
    void push_pcm_s16(const int16_t *samples, size_t frames);
    void set_test_tone(bool enabled);
    void set_volume(float vol);
    void set_output_mute(bool muted);
    void set_capture_mute(bool muted);

    bool running() const { return pb_running_.load(std::memory_order_acquire); }
    bool capture_running() const { return cap_running_.load(std::memory_order_acquire); }
    bool test_tone() const { return test_tone_.load(std::memory_order_relaxed); }
    bool output_mute() const { return out_mute_.load(std::memory_order_relaxed); }
    bool capture_mute() const { return cap_mute_.load(std::memory_order_relaxed); }
    int selected_playback_idx() const { return pb_idx_.load(std::memory_order_relaxed); }
    int selected_capture_idx() const { return cap_idx_.load(std::memory_order_relaxed); }
    float fill_ratio() const { return pb_ring_.fill_ratio(); }
    float mic_level() const { return mic_level_.load(std::memory_order_relaxed); }
    uint32_t sample_rate() const { return pb_guest_rate_.load(std::memory_order_relaxed); }
    uint16_t sample_channels() const { return pb_guest_ch_.load(std::memory_order_relaxed); }
    uint16_t sample_bits() const { return pb_guest_bits_.load(std::memory_order_relaxed); }
    uint32_t capture_sample_rate() const { return cap_guest_rate_.load(std::memory_order_relaxed); }
    uint16_t capture_channels() const { return cap_guest_ch_.load(std::memory_order_relaxed); }
    uint64_t frames_pushed() const { return frames_pushed_.load(std::memory_order_relaxed); }
    uint64_t frames_dropped() const { return pb_ring_.dropped_frames(); }
    uint64_t frames_played() const { return frames_played_.load(std::memory_order_relaxed); }
    uint64_t underruns() const { return underruns_.load(std::memory_order_relaxed); }
    std::string last_error() const;

    CaptureCallback on_capture;

private:
    static void playback_cb(void *device, void *out, const void *in, uint32_t frames);
    static void capture_cb(void *device, void *out, const void *in, uint32_t frames);
    void ensure_context_locked();
    void set_error(const std::string &msg);
    bool open_pb_device(int device_idx, uint32_t dev_rate, uint16_t dev_ch,
                        void **out_dev, int *out_rc);
    bool open_cap_device(int device_idx, uint32_t dev_rate, uint16_t dev_ch,
                         void **out_dev, int *out_rc);

    mutable std::mutex dev_mu_;
    void *ctx_ = nullptr;
    std::vector<AudioDeviceInfo> pb_devs_;
    std::vector<AudioDeviceInfo> cap_devs_;
    std::vector<uint8_t> pb_ids_;
    std::vector<uint8_t> cap_ids_;
    size_t dev_id_stride_ = 0;

    std::mutex pb_life_mu_;
    std::mutex pb_prod_mu_;
    void *pb_dev_ = nullptr;
    std::atomic<bool> pb_running_{false};
    std::atomic<int> pb_idx_{-1};
    std::atomic<uint32_t> pb_guest_rate_{48000u};
    std::atomic<uint16_t> pb_guest_ch_{2u};
    std::atomic<uint16_t> pb_guest_bits_{16u};
    std::atomic<uint32_t> pb_dev_rate_{48000u};
    std::atomic<uint16_t> pb_dev_ch_{2u};

    sim_audio::AudioSpscRing pb_ring_;
    sim_audio::LinearResampler pb_resamp_;
    std::vector<int16_t> pb_conv_buf_;
    std::vector<int16_t> pb_resamp_buf_;

    std::mutex cap_life_mu_;
    void *cap_dev_ = nullptr;
    std::atomic<bool> cap_running_{false};
    std::atomic<int> cap_idx_{-1};
    std::atomic<uint32_t> cap_guest_rate_{48000u};
    std::atomic<uint16_t> cap_guest_ch_{2u};
    std::atomic<uint16_t> cap_dev_ch_{2u};

    mutable std::mutex err_mu_;
    std::string last_error_;

    std::atomic<bool> test_tone_{false};
    std::atomic<bool> out_mute_{false};
    std::atomic<bool> cap_mute_{false};
    std::atomic<float> volume_{0.25f};
    std::atomic<float> mic_level_{0.0f};
    std::atomic<uint64_t> frames_pushed_{0};
    std::atomic<uint64_t> frames_played_{0};
    std::atomic<uint64_t> underruns_{0};
    double tone_phase_ = 0.0;
};
