#pragma once

#include "h264_stateless.h"
#include "sim_protocol.h"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

/* Dedicated worker thread decoupling FFmpeg stateless H.264 decoding from the
 * NetBridge TCP receive loop and serializing session resets cleanly. */
class VdecWorker {
public:
    using FrameEmit = std::function<void(uint32_t session_id, uint32_t slot,
                                         uint32_t w, uint32_t h, uint32_t bpl,
                                         const uint8_t *nv12, size_t len)>;
    using DoneEmit = std::function<void(uint32_t session_id, uint32_t seq, uint32_t status)>;

    VdecWorker();
    ~VdecWorker();

    void start();
    void stop();

    void enqueue(const sim_vdec_req_hdr_t &hdr,
                 const uint8_t *ctrl, size_t ctrl_len,
                 const uint8_t *nal, size_t nal_len);
    void reset(uint32_t new_session_id);

    uint64_t decoded_frames() const { return dec_.decoded_frames(); }
    uint64_t dropped_unmapped() const { return dec_.dropped_unmapped(); }

    FrameEmit on_frame;
    DoneEmit on_done;

private:
    struct Job {
        bool is_reset = false;
        uint32_t reset_session_id = 0;
        sim_vdec_req_hdr_t hdr{};
        std::vector<uint8_t> ctrl;
        std::vector<uint8_t> nal;
    };

    void run_loop();

    H264StatelessDecoder dec_;
    std::mutex mu_;
    std::condition_variable cv_;
    std::deque<Job> queue_;
    std::atomic<bool> running_{false};
    std::atomic<uint32_t> min_session_{0};
    std::thread worker_;
};
