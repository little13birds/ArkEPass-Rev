#pragma once

#include "sim_protocol.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <thread>

/* Loopback TCP bridge for QEMU's virtio-serial ports with per-channel tx mutexes
 * so large VDEC NV12 replies never block keys, IMU, or audio capture. */
class NetBridge {
public:
    using FrameCallback = std::function<void(const sim_fb_hdr_t &, const uint8_t *, size_t)>;
    using FrameRectCallback = std::function<void(const sim_fb_rect_hdr_t &, const uint8_t *, size_t)>;
    using AudioCallback = std::function<void(const uint8_t *data, size_t bytes, uint16_t ch, uint16_t bits)>;
    using AudioFmtCallback = std::function<void(uint32_t rate, uint16_t ch, uint16_t bits)>;
    using AudioCapCtlCallback = std::function<void(const sim_audio_cap_ctl_t &)>;
    using AudioVolCallback = std::function<void(uint32_t vol_pct)>;
    using VdecReqCallback = std::function<void(const sim_vdec_req_hdr_t &, const uint8_t *ctrl, size_t ctrl_len, const uint8_t *nal, size_t nal_len)>;
    using VdecResetCallback = std::function<void(uint32_t session_id)>;

    NetBridge();
    ~NetBridge();

    bool start(uint16_t base_port = 0);
    void stop();

    void send_key(uint16_t ev_key_code, bool pressed);
    void send_cmd(uint32_t cmd, uint32_t arg = 0);
    void send_imu(const sim_imu_pkt_t &pkt);
    void send_audio_capture(const int16_t *samples, size_t frames, uint16_t channels);
    void send_vdec_frame(uint32_t session_id, uint32_t slot, uint32_t w, uint32_t h,
                         uint32_t bpl, const uint8_t *nv12, size_t len);
    void send_vdec_done(uint32_t session_id, uint32_t seq, uint32_t status);

    bool fb_connected() const { return conn_[0].load(); }
    bool ctrl_connected() const { return conn_[1].load(); }
    bool audio_connected() const { return conn_[2].load(); }
    bool imu_connected() const { return conn_[3].load(); }
    bool video_connected() const { return conn_[4].load(); }
    bool any_connected() const {
        return conn_[0].load() || conn_[1].load() || conn_[2].load() ||
               conn_[3].load() || conn_[4].load();
    }

    FrameCallback on_frame;
    FrameRectCallback on_frame_rect;
    AudioCallback on_audio;
    AudioFmtCallback on_audio_fmt;
    AudioCapCtlCallback on_audio_cap_ctl;
    AudioVolCallback on_audio_vol;
    VdecReqCallback on_vdec_req;
    VdecResetCallback on_vdec_reset;

private:
    bool send_packet(int ch, uint16_t type, const void *payload, uint32_t len);
    void listen_loop(uint16_t port, int channel);

    std::atomic<bool> running_{false};
    std::atomic<bool> conn_[5]{};
    std::mutex tx_mu_[5];
    intptr_t socks_[5]{ -1, -1, -1, -1, -1 };
    std::thread threads_[5];
};
