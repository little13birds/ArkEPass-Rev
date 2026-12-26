#pragma once

#include "sim_protocol.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <vector>

/* Real stateless H.264 decoder backed by FFmpeg libavcodec.
 * Reconstructs ITU-T H.264 Annex-B SPS/PPS NALs directly from Linux 5.4
 * V4L2 h264-ctrls.h blobs, matching guest h264_dpb reorder behavior:
 *   - No-B streams: VUI max_num_reorder_frames=0 (immediate 1-in-1-out).
 *   - B-frame streams (e.g. has_b_frames=2): auto-switches to reorder=2 and
 *     replays the tiny current GOP cache so 100% of I/P/B frames decode cleanly
 *     to their exact (session_id, cap_slot) via ts_ns mapping.
 *   - Flushes pending delayed frames cleanly before every mid-stream/loop IDR.
 *   - Resets completely whenever session_id changes or reset() is called. */
class H264StatelessDecoder {
public:
    using FrameCallback = std::function<void(uint32_t session_id, uint32_t slot,
                                             uint32_t w, uint32_t h, uint32_t bpl,
                                             const uint8_t *nv12, size_t len)>;

    H264StatelessDecoder();
    ~H264StatelessDecoder();

    int decode_request(const sim_vdec_req_hdr_t &hdr,
                       const uint8_t *ctrl_blob, size_t ctrl_len,
                       const uint8_t *nal_data, size_t nal_len,
                       const FrameCallback &on_frame);

    void flush(const FrameCallback &on_frame);
    void reset(uint32_t new_session_id = 0);

    uint64_t decoded_frames() const { return decoded_frames_.load(std::memory_order_relaxed); }
    uint64_t dropped_unmapped() const { return dropped_unmapped_.load(std::memory_order_relaxed); }
    bool detected_bframes() const { return stream_has_b_; }

private:
    struct SlotInfo { uint32_t session_id, slot, bpl, align_h, w, h; };
    struct CachedPkt { std::vector<uint8_t> nal; int64_t pts; bool is_idr; };

    void ensure_decoder_locked();
    void close_decoder_locked();
    void reset_locked(uint32_t new_session_id, bool set_session);
    void drain_frames_locked(const FrameCallback &on_frame, bool emit_callback);
    void emit_frame_locked(void *raw_frm, const SlotInfo &info, const FrameCallback &on_frame);

    std::mutex mu_;
    void *dec_ctx_ = nullptr;   /* AVCodecContext* */
    void *sws_ctx_ = nullptr;   /* SwsContext* */
    void *pkt_ = nullptr;       /* AVPacket* */
    void *frm_ = nullptr;       /* AVFrame* */
    int sws_w_ = 0, sws_h_ = 0, sws_fmt_ = -1;
    int sws_dst_w_ = 0, sws_dst_h_ = 0, sws_dst_bpl_ = 0;

    bool has_session_ = false;
    uint32_t cur_session_ = 0;
    bool stream_has_b_ = false;
    int reorder_frames_ = 0;

    std::vector<uint8_t> last_sps_;
    std::vector<uint8_t> last_pps_;
    std::vector<uint8_t> sps_nal_;
    std::vector<uint8_t> pps_nal_;
    std::vector<uint8_t> pkt_buf_;
    std::vector<uint8_t> nv12_buf_;
    std::vector<CachedPkt> gop_cache_;
    std::map<int64_t, SlotInfo> ts_map_;
    std::set<int64_t> skip_replayed_pts_;

    std::atomic<uint64_t> decoded_frames_{0};
    std::atomic<uint64_t> dropped_unmapped_{0};
};
