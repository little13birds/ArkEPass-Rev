#include "h264_stateless.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/imgutils.h>
#include <libswscale/swscale.h>
}

#include <algorithm>
#include <cstring>

namespace {
#pragma pack(push, 1)
struct K54H264Sps {
    uint8_t profile_idc;
    uint8_t constraint_set_flags;
    uint8_t level_idc;
    uint8_t seq_parameter_set_id;
    uint8_t chroma_format_idc;
    uint8_t bit_depth_luma_minus8;
    uint8_t bit_depth_chroma_minus8;
    uint8_t log2_max_frame_num_minus4;
    uint8_t pic_order_cnt_type;
    uint8_t log2_max_pic_order_cnt_lsb_minus4;
    uint8_t max_num_ref_frames;
    uint8_t num_ref_frames_in_pic_order_cnt_cycle;
    int32_t offset_for_ref_frame[255];
    int32_t offset_for_non_ref_pic;
    int32_t offset_for_top_to_bottom_field;
    uint16_t pic_width_in_mbs_minus1;
    uint16_t pic_height_in_map_units_minus1;
    uint32_t flags;
};

struct K54H264Pps {
    uint8_t pic_parameter_set_id;
    uint8_t seq_parameter_set_id;
    uint8_t num_slice_groups_minus1;
    uint8_t num_ref_idx_l0_default_active_minus1;
    uint8_t num_ref_idx_l1_default_active_minus1;
    uint8_t weighted_bipred_idc;
    int8_t pic_init_qp_minus26;
    int8_t pic_init_qs_minus26;
    int8_t chroma_qp_index_offset;
    int8_t second_chroma_qp_index_offset;
    uint16_t flags;
};

struct K54H264ScalingMatrix {
    uint8_t scaling_list_4x4[6][16];
    uint8_t scaling_list_8x8[6][64];
};
#pragma pack(pop)

constexpr size_t kSpsSize = 1048;
constexpr size_t kPpsSize = 12;
constexpr size_t kSmSize = 480;
constexpr size_t kSliceSize = 896;
constexpr size_t kDecSize = 400;
constexpr size_t kMinCtrlBlob = kSpsSize + kPpsSize + kSmSize + kSliceSize + kDecSize;

constexpr uint32_t kSpsFlagSeparateColourPlane = 0x01;
constexpr uint32_t kSpsFlagDeltaPicOrderAlwaysZero = 0x04;
constexpr uint32_t kSpsFlagGapsInFrameNumAllowed = 0x08;
constexpr uint32_t kSpsFlagFrameMbsOnly = 0x10;
constexpr uint32_t kSpsFlagMbAdaptiveFrameField = 0x20;
constexpr uint32_t kSpsFlagDirect8x8Inference = 0x40;

constexpr uint16_t kPpsFlagEntropyCodingMode = 0x0001;
constexpr uint16_t kPpsFlagBottomFieldPicOrder = 0x0002;
constexpr uint16_t kPpsFlagWeightedPred = 0x0004;
constexpr uint16_t kPpsFlagDeblockingFilter = 0x0008;
constexpr uint16_t kPpsFlagConstrainedIntra = 0x0010;
constexpr uint16_t kPpsFlagRedundantPicCnt = 0x0020;
constexpr uint16_t kPpsFlagTransform8x8 = 0x0040;
constexpr uint16_t kPpsFlagPicScalingMatrix = 0x0080;

class BitWriter {
public:
    void u(int bits, uint32_t val)
    {
        for (int i = bits - 1; i >= 0; --i) {
            cur_ = static_cast<uint8_t>((cur_ << 1) | ((val >> i) & 1u));
            if (++nbits_ == 8) {
                bytes_.push_back(cur_);
                cur_ = 0;
                nbits_ = 0;
            }
        }
    }
    void ue(uint32_t val)
    {
        uint32_t v = val + 1u;
        int len = 0;
        for (uint32_t t = v; t > 0; t >>= 1) ++len;
        for (int i = 0; i < len - 1; ++i) u(1, 0);
        u(len, v);
    }
    void se(int32_t val)
    {
        uint32_t k = (val <= 0) ? static_cast<uint32_t>(-2 * val)
                                : static_cast<uint32_t>(2 * val - 1);
        ue(k);
    }
    void rbsp_trailing_bits()
    {
        u(1, 1);
        while (nbits_ != 0) u(1, 0);
    }
    std::vector<uint8_t> to_annexb_nal(uint8_t nal_header) const
    {
        std::vector<uint8_t> out;
        out.reserve(bytes_.size() + 8);
        out.push_back(0x00);
        out.push_back(0x00);
        out.push_back(0x00);
        out.push_back(0x01);
        out.push_back(nal_header);
        int zeros = 0;
        for (uint8_t b : bytes_) {
            if (zeros >= 2 && b <= 0x03) {
                out.push_back(0x03);
                zeros = 0;
            }
            out.push_back(b);
            zeros = (b == 0x00) ? zeros + 1 : 0;
        }
        return out;
    }

private:
    std::vector<uint8_t> bytes_;
    uint8_t cur_ = 0;
    int nbits_ = 0;
};

/* Parse slice_type % 5 directly from raw VCL slice NAL (ABI-independent).
 * Returns 0=P, 1=B, 2=I, 3=SP, 4=SI, or -1 if non-VCL/invalid. */
int peek_slice_type(const uint8_t *nal, size_t len)
{
    if (!nal || len < 2) return -1;
    uint8_t nt = nal[0] & 0x1F;
    if (nt != 1 && nt != 5) return -1;

    /* Read up to 16 RBSP bytes after nal header (removing emulation prevention) */
    uint8_t rbsp[16]{};
    size_t rlen = 0;
    int zeros = 0;
    for (size_t i = 1; i < len && rlen < sizeof(rbsp); ++i) {
        if (zeros >= 2 && nal[i] == 0x03) {
            zeros = 0;
            continue;
        }
        rbsp[rlen++] = nal[i];
        zeros = (nal[i] == 0x00) ? zeros + 1 : 0;
    }

    size_t pos = 0;
    auto read_bit = [&]() -> int {
        if (pos >= rlen * 8) return -1;
        int b = (rbsp[pos >> 3] >> (7 - (pos & 7))) & 1;
        ++pos;
        return b;
    };
    auto read_ue = [&]() -> int {
        int z = 0;
        for (;;) {
            int b = read_bit();
            if (b < 0 || z > 16) return -1;
            if (b == 1) break;
            ++z;
        }
        uint32_t v = 0;
        for (int i = 0; i < z; ++i) {
            int b = read_bit();
            if (b < 0) return -1;
            v = (v << 1) | static_cast<uint32_t>(b);
        }
        return static_cast<int>(((1u << z) - 1u) + v);
    };

    if (read_ue() < 0) return -1; /* first_mb_in_slice */
    int st = read_ue();
    if (st < 0) return -1;
    return st % 5;
}

std::vector<uint8_t> build_sps_nal(const K54H264Sps &s, int max_num_reorder_frames)
{
    BitWriter bw;
    bw.u(8, s.profile_idc);
    bw.u(8, s.constraint_set_flags);
    bw.u(8, s.level_idc);
    bw.ue(s.seq_parameter_set_id);

    if (s.profile_idc == 100 || s.profile_idc == 110 || s.profile_idc == 122 ||
        s.profile_idc == 244 || s.profile_idc == 44  || s.profile_idc == 83  ||
        s.profile_idc == 86  || s.profile_idc == 118 || s.profile_idc == 128) {
        bw.ue(s.chroma_format_idc);
        if (s.chroma_format_idc == 3)
            bw.u(1, (s.flags & kSpsFlagSeparateColourPlane) ? 1 : 0);
        bw.ue(s.bit_depth_luma_minus8);
        bw.ue(s.bit_depth_chroma_minus8);
        bw.u(1, (s.flags & 0x02u) ? 1 : 0);
        bw.u(1, 0); /* seq_scaling_matrix_present_flag */
    }

    bw.ue(s.log2_max_frame_num_minus4);
    bw.ue(s.pic_order_cnt_type);
    if (s.pic_order_cnt_type == 0) {
        bw.ue(s.log2_max_pic_order_cnt_lsb_minus4);
    } else if (s.pic_order_cnt_type == 1) {
        bw.u(1, (s.flags & kSpsFlagDeltaPicOrderAlwaysZero) ? 1 : 0);
        bw.se(s.offset_for_non_ref_pic);
        bw.se(s.offset_for_top_to_bottom_field);
        bw.ue(s.num_ref_frames_in_pic_order_cnt_cycle);
        for (int i = 0; i < s.num_ref_frames_in_pic_order_cnt_cycle; ++i)
            bw.se(s.offset_for_ref_frame[i]);
    }
    bw.ue(s.max_num_ref_frames);
    bw.u(1, (s.flags & kSpsFlagGapsInFrameNumAllowed) ? 1 : 0);
    bw.ue(s.pic_width_in_mbs_minus1);
    bw.ue(s.pic_height_in_map_units_minus1);
    bool frame_mbs_only = (s.flags & kSpsFlagFrameMbsOnly) != 0;
    bw.u(1, frame_mbs_only ? 1 : 0);
    if (!frame_mbs_only)
        bw.u(1, (s.flags & kSpsFlagMbAdaptiveFrameField) ? 1 : 0);
    bw.u(1, (s.flags & kSpsFlagDirect8x8Inference) ? 1 : 0);
    bw.u(1, 0); /* frame_cropping_flag */

    /* VUI bitstream_restriction: exact reorder depth (0 for non-B, 2 for B-pyramid) */
    uint32_t reorder = static_cast<uint32_t>(std::max(0, max_num_reorder_frames));
    uint32_t dpb_max = std::max<uint32_t>(reorder, std::max<uint32_t>(1u, s.max_num_ref_frames));
    bw.u(1, 1); /* vui_parameters_present_flag */
    bw.u(1, 0); /* aspect_ratio_info_present_flag */
    bw.u(1, 0); /* overscan_info_present_flag */
    bw.u(1, 0); /* video_signal_type_present_flag */
    bw.u(1, 0); /* chroma_loc_info_present_flag */
    bw.u(1, 0); /* timing_info_present_flag */
    bw.u(1, 0); /* nal_hrd_parameters_present_flag */
    bw.u(1, 0); /* vcl_hrd_parameters_present_flag */
    bw.u(1, 0); /* pic_struct_present_flag */
    bw.u(1, 1); /* bitstream_restriction_flag */
    bw.u(1, 1); /* motion_vectors_over_pic_boundaries_flag */
    bw.ue(0);
    bw.ue(0);
    bw.ue(11);
    bw.ue(11);
    bw.ue(reorder);
    bw.ue(dpb_max);

    bw.rbsp_trailing_bits();
    return bw.to_annexb_nal(0x67);
}

void write_scaling_list(BitWriter &bw, const uint8_t *list, int size)
{
    static const uint8_t zigzag4[16] = {
        0, 1, 4, 8, 5, 2, 3, 6, 9, 12, 13, 10, 7, 11, 14, 15
    };
    static const uint8_t zigzag8[64] = {
        0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5,
        12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6, 7, 14, 21, 28,
        35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51,
        58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63
    };
    int last_scale = 8;
    for (int i = 0; i < size; ++i) {
        int next_scale = list[size == 16 ? zigzag4[i] : zigzag8[i]];
        int delta = next_scale - last_scale;
        if (delta > 127) delta -= 256;
        if (delta < -128) delta += 256;
        bw.se(delta);
        last_scale = next_scale;
    }
}

std::vector<uint8_t> build_pps_nal(const K54H264Pps &p, const K54H264ScalingMatrix &sm,
                                   uint8_t chroma_format_idc)
{
    BitWriter bw;
    bw.ue(p.pic_parameter_set_id);
    bw.ue(p.seq_parameter_set_id);
    bw.u(1, (p.flags & kPpsFlagEntropyCodingMode) ? 1 : 0);
    bw.u(1, (p.flags & kPpsFlagBottomFieldPicOrder) ? 1 : 0);
    bw.ue(p.num_slice_groups_minus1);
    bw.ue(p.num_ref_idx_l0_default_active_minus1);
    bw.ue(p.num_ref_idx_l1_default_active_minus1);
    bw.u(1, (p.flags & kPpsFlagWeightedPred) ? 1 : 0);
    bw.u(2, p.weighted_bipred_idc);
    bw.se(p.pic_init_qp_minus26);
    bw.se(p.pic_init_qs_minus26);
    bw.se(p.chroma_qp_index_offset);
    bw.u(1, (p.flags & kPpsFlagDeblockingFilter) ? 1 : 0);
    bw.u(1, (p.flags & kPpsFlagConstrainedIntra) ? 1 : 0);
    bw.u(1, (p.flags & kPpsFlagRedundantPicCnt) ? 1 : 0);

    bool has_ext = (p.flags & (kPpsFlagTransform8x8 | kPpsFlagPicScalingMatrix)) != 0 ||
                   (p.second_chroma_qp_index_offset != p.chroma_qp_index_offset);
    if (has_ext) {
        bw.u(1, (p.flags & kPpsFlagTransform8x8) ? 1 : 0);
        bool has_sm = (p.flags & kPpsFlagPicScalingMatrix) != 0;
        bw.u(1, has_sm ? 1 : 0);
        if (has_sm) {
            int n8 = (chroma_format_idc == 3) ? 6 : 2;
            int total = 6 + ((p.flags & kPpsFlagTransform8x8) ? n8 : 0);
            for (int i = 0; i < total; ++i) {
                bw.u(1, 1);
                if (i < 6) write_scaling_list(bw, sm.scaling_list_4x4[i], 16);
                else write_scaling_list(bw, sm.scaling_list_8x8[i - 6], 64);
            }
        }
        bw.se(p.second_chroma_qp_index_offset);
    }
    bw.rbsp_trailing_bits();
    return bw.to_annexb_nal(0x68);
}

void yuv420p_to_nv12_crop(const AVFrame *frm, uint32_t copy_w, uint32_t copy_h,
                          uint8_t *dst_y, uint8_t *dst_uv, uint32_t bpl)
{
    for (uint32_t y = 0; y < copy_h; ++y) {
        std::memcpy(dst_y + static_cast<size_t>(y) * bpl,
                    frm->data[0] + static_cast<size_t>(y) * frm->linesize[0],
                    copy_w);
    }
    const uint32_t ch = copy_h / 2u;
    const uint32_t cw = copy_w / 2u;
    for (uint32_t y = 0; y < ch; ++y) {
        const uint8_t *u = frm->data[1] + static_cast<size_t>(y) * frm->linesize[1];
        const uint8_t *v = frm->data[2] + static_cast<size_t>(y) * frm->linesize[2];
        uint8_t *uv = dst_uv + static_cast<size_t>(y) * bpl;
        for (uint32_t x = 0; x < cw; ++x) {
            uv[x * 2 + 0] = u[x];
            uv[x * 2 + 1] = v[x];
        }
    }
}
} // namespace

H264StatelessDecoder::H264StatelessDecoder() = default;

H264StatelessDecoder::~H264StatelessDecoder()
{
    std::lock_guard<std::mutex> lock(mu_);
    close_decoder_locked();
}

void H264StatelessDecoder::ensure_decoder_locked()
{
    if (!pkt_) pkt_ = av_packet_alloc();
    if (!frm_) frm_ = av_frame_alloc();
    if (dec_ctx_) return;

    const AVCodec *codec = avcodec_find_decoder(AV_CODEC_ID_H264);
    if (!codec) return;
    AVCodecContext *ctx = avcodec_alloc_context3(codec);
    if (!ctx) return;
    ctx->thread_count = 1;
    if (avcodec_open2(ctx, codec, nullptr) < 0) {
        avcodec_free_context(&ctx);
        return;
    }
    dec_ctx_ = ctx;
}

void H264StatelessDecoder::close_decoder_locked()
{
    if (sws_ctx_) {
        sws_freeContext(static_cast<SwsContext *>(sws_ctx_));
        sws_ctx_ = nullptr;
    }
    if (dec_ctx_) {
        auto *ctx = static_cast<AVCodecContext *>(dec_ctx_);
        avcodec_free_context(&ctx);
        dec_ctx_ = nullptr;
    }
    if (frm_) {
        auto *f = static_cast<AVFrame *>(frm_);
        av_frame_free(&f);
        frm_ = nullptr;
    }
    if (pkt_) {
        auto *p = static_cast<AVPacket *>(pkt_);
        av_packet_free(&p);
        pkt_ = nullptr;
    }
    sws_w_ = sws_h_ = sws_fmt_ = -1;
    sws_dst_w_ = sws_dst_h_ = sws_dst_bpl_ = 0;
}

void H264StatelessDecoder::reset_locked(uint32_t new_session_id, bool set_session)
{
    close_decoder_locked();
    last_sps_.clear();
    last_pps_.clear();
    sps_nal_.clear();
    pps_nal_.clear();
    gop_cache_.clear();
    ts_map_.clear();
    skip_replayed_pts_.clear();
    stream_has_b_ = false;
    reorder_frames_ = 0;
    if (set_session) {
        has_session_ = true;
        cur_session_ = new_session_id;
    } else {
        has_session_ = false;
        cur_session_ = 0;
    }
}

void H264StatelessDecoder::reset(uint32_t new_session_id)
{
    std::lock_guard<std::mutex> lock(mu_);
    reset_locked(new_session_id, new_session_id != 0);
}

void H264StatelessDecoder::emit_frame_locked(void *raw_frm, const SlotInfo &info,
                                             const FrameCallback &on_frame)
{
    auto *frm = static_cast<AVFrame *>(raw_frm);
    uint32_t dw = info.w ? info.w : static_cast<uint32_t>(frm->width);
    uint32_t dh = info.h ? info.h : static_cast<uint32_t>(frm->height);
    uint32_t bpl = info.bpl ? info.bpl : ((dw + 31u) & ~31u);
    uint32_t ah = info.align_h ? info.align_h : ((dh + 31u) & ~31u);
    if (bpl < dw) bpl = (dw + 31u) & ~31u;
    if (ah < dh) ah = (dh + 31u) & ~31u;

    size_t y_plane = static_cast<size_t>(bpl) * ah;
    size_t nv12_size = y_plane * 3u / 2u;
    if (nv12_buf_.size() != nv12_size)
        nv12_buf_.resize(nv12_size);
    /* Fill padding to limited-range black (Y=16, UV=128), never green (0,0,0) */
    std::memset(nv12_buf_.data(), 16, y_plane);
    std::memset(nv12_buf_.data() + y_plane, 128, nv12_size - y_plane);

    if (frm->format == AV_PIX_FMT_YUV420P &&
        frm->width >= static_cast<int>(dw) &&
        frm->height >= static_cast<int>(dh)) {
        yuv420p_to_nv12_crop(frm, dw & ~1u, dh & ~1u,
                             nv12_buf_.data(), nv12_buf_.data() + y_plane, bpl);
    } else {
        if (!sws_ctx_ || sws_w_ != frm->width || sws_h_ != frm->height ||
            sws_fmt_ != frm->format || sws_dst_w_ != static_cast<int>(dw) ||
            sws_dst_h_ != static_cast<int>(dh)) {
            if (sws_ctx_) sws_freeContext(static_cast<SwsContext *>(sws_ctx_));
            sws_w_ = frm->width;
            sws_h_ = frm->height;
            sws_fmt_ = frm->format;
            sws_dst_w_ = static_cast<int>(dw);
            sws_dst_h_ = static_cast<int>(dh);
            sws_dst_bpl_ = static_cast<int>(bpl);
            sws_ctx_ = sws_getContext(sws_w_, sws_h_, static_cast<AVPixelFormat>(sws_fmt_),
                                      sws_dst_w_, sws_dst_h_, AV_PIX_FMT_NV12,
                                      SWS_BILINEAR, nullptr, nullptr, nullptr);
        }
        if (sws_ctx_) {
            uint8_t *dst_data[4] = { nv12_buf_.data(), nv12_buf_.data() + y_plane, nullptr, nullptr };
            int dst_linesize[4] = { static_cast<int>(bpl), static_cast<int>(bpl), 0, 0 };
            sws_scale(static_cast<SwsContext *>(sws_ctx_), frm->data, frm->linesize,
                      0, frm->height, dst_data, dst_linesize);
        }
    }

    decoded_frames_.fetch_add(1, std::memory_order_relaxed);
    if (on_frame)
        on_frame(info.session_id, info.slot, dw, dh, bpl, nv12_buf_.data(), nv12_size);
}

void H264StatelessDecoder::drain_frames_locked(const FrameCallback &on_frame, bool emit_callback)
{
    if (!dec_ctx_ || !frm_) return;
    auto *ctx = static_cast<AVCodecContext *>(dec_ctx_);
    auto *frm = static_cast<AVFrame *>(frm_);
    while (avcodec_receive_frame(ctx, frm) == 0) {
        if (emit_callback && frm->pts != AV_NOPTS_VALUE) {
            auto sit = skip_replayed_pts_.find(frm->pts);
            if (sit != skip_replayed_pts_.end()) {
                skip_replayed_pts_.erase(sit);
            } else {
                auto it = ts_map_.find(frm->pts);
                if (it != ts_map_.end() && it->second.session_id == cur_session_) {
                    SlotInfo info = it->second;
                    ts_map_.erase(it);
                    emit_frame_locked(frm, info, on_frame);
                } else {
                    dropped_unmapped_.fetch_add(1, std::memory_order_relaxed);
                }
            }
        }
        av_frame_unref(frm);
    }
}

void H264StatelessDecoder::flush(const FrameCallback &on_frame)
{
    std::lock_guard<std::mutex> lock(mu_);
    if (!dec_ctx_) return;
    auto *ctx = static_cast<AVCodecContext *>(dec_ctx_);
    avcodec_send_packet(ctx, nullptr);
    drain_frames_locked(on_frame, true);
    avcodec_flush_buffers(ctx);
}

int H264StatelessDecoder::decode_request(const sim_vdec_req_hdr_t &hdr,
                                         const uint8_t *ctrl_blob, size_t ctrl_len,
                                         const uint8_t *nal_data, size_t nal_len,
                                         const FrameCallback &on_frame)
{
    if (!ctrl_blob || ctrl_len < kMinCtrlBlob || !nal_data || nal_len == 0)
        return -1;

    std::lock_guard<std::mutex> lock(mu_);
    if (!has_session_ || hdr.session_id != cur_session_)
        reset_locked(hdr.session_id, true);

    ensure_decoder_locked();
    if (!dec_ctx_ || !pkt_ || !frm_) return -1;

    K54H264Sps sps{};
    K54H264Pps pps{};
    K54H264ScalingMatrix sm{};
    std::memcpy(&sps, ctrl_blob, sizeof(sps));
    std::memcpy(&pps, ctrl_blob + kSpsSize, sizeof(pps));
    std::memcpy(&sm, ctrl_blob + kSpsSize + kPpsSize, sizeof(sm));

    bool sps_changed = (last_sps_.size() != sizeof(sps) ||
                        std::memcmp(last_sps_.data(), &sps, sizeof(sps)) != 0);
    bool pps_changed = (last_pps_.size() != sizeof(pps) ||
                        std::memcmp(last_pps_.data(), &pps, sizeof(pps)) != 0);
    if (sps_changed) {
        last_sps_.assign(reinterpret_cast<const uint8_t *>(&sps),
                         reinterpret_cast<const uint8_t *>(&sps) + sizeof(sps));
        sps_nal_ = build_sps_nal(sps, reorder_frames_);
    }
    if (pps_changed) {
        last_pps_.assign(reinterpret_cast<const uint8_t *>(&pps),
                         reinterpret_cast<const uint8_t *>(&pps) + sizeof(pps));
        pps_nal_ = build_pps_nal(pps, sm, sps.chroma_format_idc);
    }

    uint8_t nal_type = nal_data[0] & 0x1F;
    bool is_idr = (nal_type == 5);
    int slice_type = peek_slice_type(nal_data, nal_len);

    auto *ctx = static_cast<AVCodecContext *>(dec_ctx_);
    auto *pkt = static_cast<AVPacket *>(pkt_);

    /* Flush any delayed frames from the previous GOP before starting a new IDR
     * (handles EOS loop wrap and mid-stream IDR cleanly with zero flashback). */
    if (is_idr && !ts_map_.empty()) {
        avcodec_send_packet(ctx, nullptr);
        drain_frames_locked(on_frame, true);
        avcodec_flush_buffers(ctx);
        ts_map_.clear();
    }

    bool param_changed = sps_changed || pps_changed || is_idr;

    /* Auto-upgrade from reorder=0 to reorder=2 upon the very first B-slice in
     * this session, replaying the cached GOP prefix so B-pyramid decodes 100%
     * identically to native FFmpeg without losing a single frame. */
    if (!stream_has_b_ && slice_type == 1) {
        stream_has_b_ = true;
        reorder_frames_ = 2;
        sps_nal_ = build_sps_nal(sps, reorder_frames_);

        close_decoder_locked();
        ensure_decoder_locked();
        if (!dec_ctx_ || !pkt_ || !frm_) return -1;
        ctx = static_cast<AVCodecContext *>(dec_ctx_);
        pkt = static_cast<AVPacket *>(pkt_);

        /* Replay cached non-B prefix silently to restore reference DPB */
        ts_map_.clear();
        skip_replayed_pts_.clear();
        for (const auto &cp : gop_cache_) {
            skip_replayed_pts_.insert(cp.pts);
            pkt_buf_.clear();
            if (cp.is_idr) {
                pkt_buf_.insert(pkt_buf_.end(), sps_nal_.begin(), sps_nal_.end());
                pkt_buf_.insert(pkt_buf_.end(), pps_nal_.begin(), pps_nal_.end());
            }
            pkt_buf_.push_back(0x00); pkt_buf_.push_back(0x00);
            pkt_buf_.push_back(0x00); pkt_buf_.push_back(0x01);
            pkt_buf_.insert(pkt_buf_.end(), cp.nal.begin(), cp.nal.end());

            av_packet_unref(pkt);
            if (av_new_packet(pkt, static_cast<int>(pkt_buf_.size())) == 0) {
                std::memcpy(pkt->data, pkt_buf_.data(), pkt_buf_.size());
                pkt->pts = cp.pts;
                pkt->dts = cp.pts;
                avcodec_send_packet(ctx, pkt);
                av_packet_unref(pkt);
                drain_frames_locked(on_frame, false); /* already emitted cleanly! */
            }
        }
        gop_cache_.clear();
        param_changed = true;
    }

    int64_t pts = static_cast<int64_t>(hdr.ts_ns);
    if (!stream_has_b_) {
        if (is_idr) gop_cache_.clear();
        if (gop_cache_.size() < 16) {
            CachedPkt cp;
            cp.nal.assign(nal_data, nal_data + nal_len);
            cp.pts = pts;
            cp.is_idr = is_idr;
            gop_cache_.push_back(std::move(cp));
        }
    }

    pkt_buf_.clear();
    pkt_buf_.reserve(nal_len + sps_nal_.size() + pps_nal_.size() + 8);
    if (param_changed) {
        pkt_buf_.insert(pkt_buf_.end(), sps_nal_.begin(), sps_nal_.end());
        pkt_buf_.insert(pkt_buf_.end(), pps_nal_.begin(), pps_nal_.end());
    }
    pkt_buf_.push_back(0x00);
    pkt_buf_.push_back(0x00);
    pkt_buf_.push_back(0x00);
    pkt_buf_.push_back(0x01);
    pkt_buf_.insert(pkt_buf_.end(), nal_data, nal_data + nal_len);

    if (ts_map_.size() > 64) ts_map_.erase(ts_map_.begin());
    ts_map_[pts] = { hdr.session_id, hdr.cap_slot, hdr.bpl, hdr.align_h, hdr.coded_w, hdr.coded_h };

    av_packet_unref(pkt);
    if (av_new_packet(pkt, static_cast<int>(pkt_buf_.size())) < 0)
        return -1;
    std::memcpy(pkt->data, pkt_buf_.data(), pkt_buf_.size());
    pkt->pts = pts;
    pkt->dts = pts;

    int sr = avcodec_send_packet(ctx, pkt);
    av_packet_unref(pkt);
    if (sr < 0 && sr != AVERROR(EAGAIN))
        return -1;

    drain_frames_locked(on_frame, true);
    return 0;
}
