#include "h264_stateless.h"
#include "vdec_worker.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
}

#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

#ifndef PASSPORT_SIM_SD_DIR
#define PASSPORT_SIM_SD_DIR "<repo>/dist/passport_sim/sd"
#endif

#define CHECK(cond, msg)                                                       \
    do {                                                                       \
        if (!(cond)) {                                                         \
            std::fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, msg); \
            return 1;                                                          \
        }                                                                      \
    } while (0)

namespace {
#pragma pack(push, 1)
struct TestSps {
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

struct TestPps {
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

struct TestCtrlBlob {
    TestSps sps;
    TestPps pps;
    uint8_t sm[480];
    uint8_t slice[896];
    uint8_t dec[400];
};
#pragma pack(pop)

class BitReader {
public:
    BitReader(const uint8_t *d, size_t n) : data_(d), len_(n) {}
    uint32_t u(int bits)
    {
        uint32_t v = 0;
        for (int i = 0; i < bits; ++i) {
            if (pos_ >= len_ * 8) return v;
            v = (v << 1) | ((data_[pos_ >> 3] >> (7 - (pos_ & 7))) & 1u);
            ++pos_;
        }
        return v;
    }
    uint32_t ue()
    {
        int zeros = 0;
        while (u(1) == 0 && zeros < 32) ++zeros;
        return ((1u << zeros) - 1u) + u(zeros);
    }
    int32_t se()
    {
        uint32_t k = ue();
        return (k & 1u) ? static_cast<int32_t>((k + 1u) >> 1)
                        : -static_cast<int32_t>(k >> 1);
    }
    size_t bits_left() const { return (len_ * 8 > pos_) ? (len_ * 8 - pos_) : 0; }
    bool more_rbsp_data() const
    {
        if (pos_ >= len_ * 8) return false;
        size_t total = len_ * 8;
        /* Check if remaining bits are more than just the trailing 1000.. stop bit */
        size_t last_one = total;
        for (size_t i = total; i > pos_; --i) {
            size_t bi = i - 1;
            if ((data_[bi >> 3] >> (7 - (bi & 7))) & 1u) {
                last_one = bi;
                break;
            }
        }
        return last_one > pos_;
    }
private:
    const uint8_t *data_;
    size_t len_;
    size_t pos_ = 0;
};

std::vector<uint8_t> remove_epb(const uint8_t *d, size_t n)
{
    std::vector<uint8_t> out;
    out.reserve(n);
    int zeros = 0;
    for (size_t i = 0; i < n; ++i) {
        if (zeros >= 2 && d[i] == 0x03) {
            zeros = 0;
            continue;
        }
        out.push_back(d[i]);
        zeros = (d[i] == 0x00) ? zeros + 1 : 0;
    }
    return out;
}

void skip_scaling_list(BitReader &br, int size)
{
    int last = 8, next = 8;
    for (int j = 0; j < size; ++j) {
        if (next != 0) next = (last + br.se() + 256) % 256;
        last = (next == 0) ? last : next;
    }
}

bool parse_sps_rbsp(const uint8_t *nal, size_t n, TestSps &s)
{
    if (n < 4) return false;
    auto rbsp = remove_epb(nal + 1, n - 1);
    BitReader br(rbsp.data(), rbsp.size());
    s = TestSps{};
    s.profile_idc = static_cast<uint8_t>(br.u(8));
    s.constraint_set_flags = static_cast<uint8_t>(br.u(8));
    s.level_idc = static_cast<uint8_t>(br.u(8));
    s.seq_parameter_set_id = static_cast<uint8_t>(br.ue());
    s.chroma_format_idc = 1;
    if (s.profile_idc == 100 || s.profile_idc == 110 || s.profile_idc == 122 ||
        s.profile_idc == 244 || s.profile_idc == 44  || s.profile_idc == 83  ||
        s.profile_idc == 86  || s.profile_idc == 118 || s.profile_idc == 128) {
        s.chroma_format_idc = static_cast<uint8_t>(br.ue());
        if (s.chroma_format_idc == 3 && br.u(1)) s.flags |= 0x01;
        s.bit_depth_luma_minus8 = static_cast<uint8_t>(br.ue());
        s.bit_depth_chroma_minus8 = static_cast<uint8_t>(br.ue());
        if (br.u(1)) s.flags |= 0x02;
        if (br.u(1)) {
            int cnt = (s.chroma_format_idc != 3) ? 8 : 12;
            for (int i = 0; i < cnt; ++i)
                if (br.u(1)) skip_scaling_list(br, i < 6 ? 16 : 64);
        }
    }
    s.log2_max_frame_num_minus4 = static_cast<uint8_t>(br.ue());
    s.pic_order_cnt_type = static_cast<uint8_t>(br.ue());
    if (s.pic_order_cnt_type == 0) {
        s.log2_max_pic_order_cnt_lsb_minus4 = static_cast<uint8_t>(br.ue());
    } else if (s.pic_order_cnt_type == 1) {
        if (br.u(1)) s.flags |= 0x04;
        s.offset_for_non_ref_pic = br.se();
        s.offset_for_top_to_bottom_field = br.se();
        s.num_ref_frames_in_pic_order_cnt_cycle = static_cast<uint8_t>(br.ue());
        for (int i = 0; i < s.num_ref_frames_in_pic_order_cnt_cycle && i < 255; ++i)
            s.offset_for_ref_frame[i] = br.se();
    }
    s.max_num_ref_frames = static_cast<uint8_t>(br.ue());
    if (br.u(1)) s.flags |= 0x08;
    s.pic_width_in_mbs_minus1 = static_cast<uint16_t>(br.ue());
    s.pic_height_in_map_units_minus1 = static_cast<uint16_t>(br.ue());
    if (br.u(1)) s.flags |= 0x10;
    else if (br.u(1)) s.flags |= 0x20;
    if (br.u(1)) s.flags |= 0x40;
    return true;
}

bool parse_pps_rbsp(const uint8_t *nal, size_t n, TestPps &p)
{
    if (n < 2) return false;
    auto rbsp = remove_epb(nal + 1, n - 1);
    BitReader br(rbsp.data(), rbsp.size());
    p = TestPps{};
    p.pic_parameter_set_id = static_cast<uint8_t>(br.ue());
    p.seq_parameter_set_id = static_cast<uint8_t>(br.ue());
    if (br.u(1)) p.flags |= 0x0001; /* entropy_coding_mode_flag */
    if (br.u(1)) p.flags |= 0x0002; /* bottom_field_pic_order_in_frame_present_flag */
    p.num_slice_groups_minus1 = static_cast<uint8_t>(br.ue());
    p.num_ref_idx_l0_default_active_minus1 = static_cast<uint8_t>(br.ue());
    p.num_ref_idx_l1_default_active_minus1 = static_cast<uint8_t>(br.ue());
    if (br.u(1)) p.flags |= 0x0004; /* weighted_pred_flag */
    p.weighted_bipred_idc = static_cast<uint8_t>(br.u(2));
    p.pic_init_qp_minus26 = static_cast<int8_t>(br.se());
    p.pic_init_qs_minus26 = static_cast<int8_t>(br.se());
    p.chroma_qp_index_offset = static_cast<int8_t>(br.se());
    if (br.u(1)) p.flags |= 0x0008; /* deblocking_filter_control_present_flag */
    if (br.u(1)) p.flags |= 0x0010; /* constrained_intra_pred_flag */
    if (br.u(1)) p.flags |= 0x0020; /* redundant_pic_cnt_present_flag */
    p.second_chroma_qp_index_offset = p.chroma_qp_index_offset;
    if (br.more_rbsp_data()) {
        uint32_t t8 = br.u(1);
        uint32_t psm = br.u(1);
        if (t8) p.flags |= 0x0040; /* transform_8x8_mode_flag */
        if (psm) {
            p.flags |= 0x0080;
            int cnt = 6 + (t8 ? 2 : 0);
            for (int i = 0; i < cnt; ++i)
                if (br.u(1)) skip_scaling_list(br, i < 6 ? 16 : 64);
        }
        p.second_chroma_qp_index_offset = static_cast<int8_t>(br.se());
    }
    return true;
}

struct Sample {
    uint64_t ts_ns;
    std::vector<uint8_t> vcl_nal;
};

struct LoadedMp4 {
    int width = 0, height = 0;
    TestCtrlBlob blob{};
    std::vector<Sample> samples;
    std::map<int64_t, std::vector<uint8_t>> ref_y; /* reference luma by ts_ns */
};

bool load_mp4_and_ref(const std::string &path, int max_frames, LoadedMp4 &out)
{
    AVFormatContext *fmt = nullptr;
    if (avformat_open_input(&fmt, path.c_str(), nullptr, nullptr) < 0) return false;
    if (avformat_find_stream_info(fmt, nullptr) < 0) {
        avformat_close_input(&fmt);
        return false;
    }
    int vidx = av_find_best_stream(fmt, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    if (vidx < 0) {
        avformat_close_input(&fmt);
        return false;
    }
    AVStream *st = fmt->streams[vidx];
    out.width = st->codecpar->width;
    out.height = st->codecpar->height;
    const uint8_t *ext = st->codecpar->extradata;
    int ext_sz = st->codecpar->extradata_size;
    if (!ext || ext_sz < 7 || ext[0] != 1) {
        avformat_close_input(&fmt);
        return false;
    }
    int nal_len_sz = (ext[4] & 3) + 1;
    int num_sps = ext[5] & 0x1F;
    int off = 6;
    for (int i = 0; i < num_sps && off + 2 <= ext_sz; ++i) {
        int sl = (ext[off] << 8) | ext[off + 1]; off += 2;
        if (off + sl <= ext_sz) parse_sps_rbsp(ext + off, sl, out.blob.sps);
        off += sl;
    }
    if (off < ext_sz) {
        int num_pps = ext[off++];
        for (int i = 0; i < num_pps && off + 2 <= ext_sz; ++i) {
            int pl = (ext[off] << 8) | ext[off + 1]; off += 2;
            if (off + pl <= ext_sz) parse_pps_rbsp(ext + off, pl, out.blob.pps);
            off += pl;
        }
    }

    /* Reference standard FFmpeg decoder */
    const AVCodec *codec = avcodec_find_decoder(AV_CODEC_ID_H264);
    AVCodecContext *ref = avcodec_alloc_context3(codec);
    avcodec_parameters_to_context(ref, st->codecpar);
    avcodec_open2(ref, codec, nullptr);

    AVPacket *pkt = av_packet_alloc();
    AVFrame *frm = av_frame_alloc();
    uint64_t idx = 0;
    while (static_cast<int>(out.samples.size()) < max_frames && av_read_frame(fmt, pkt) >= 0) {
        if (pkt->stream_index != vidx) {
            av_packet_unref(pkt);
            continue;
        }
        uint64_t ts = (idx + 1) * 33333333ULL;
        int64_t orig_pts = pkt->pts;
        pkt->pts = static_cast<int64_t>(ts);
        avcodec_send_packet(ref, pkt);
        while (avcodec_receive_frame(ref, frm) == 0) {
            std::vector<uint8_t> y(static_cast<size_t>(out.width) * out.height);
            for (int r = 0; r < out.height; ++r)
                std::memcpy(y.data() + static_cast<size_t>(r) * out.width,
                            frm->data[0] + static_cast<size_t>(r) * frm->linesize[0],
                            out.width);
            out.ref_y[frm->pts] = std::move(y);
        }
        (void)orig_pts;

        /* Extract first VCL slice NAL */
        int p = 0;
        while (p + nal_len_sz <= pkt->size) {
            uint32_t nl = 0;
            for (int k = 0; k < nal_len_sz; ++k) nl = (nl << 8) | pkt->data[p + k];
            p += nal_len_sz;
            if (p + static_cast<int>(nl) > pkt->size) break;
            uint8_t nt = pkt->data[p] & 0x1F;
            if (nt == 1 || nt == 5) {
                Sample smp;
                smp.ts_ns = ts;
                smp.vcl_nal.assign(pkt->data + p, pkt->data + p + nl);
                out.samples.push_back(std::move(smp));
                break;
            }
            p += static_cast<int>(nl);
        }
        ++idx;
        av_packet_unref(pkt);
    }

    avcodec_send_packet(ref, nullptr);
    while (avcodec_receive_frame(ref, frm) == 0) {
        std::vector<uint8_t> y(static_cast<size_t>(out.width) * out.height);
        for (int r = 0; r < out.height; ++r)
            std::memcpy(y.data() + static_cast<size_t>(r) * out.width,
                        frm->data[0] + static_cast<size_t>(r) * frm->linesize[0],
                        out.width);
        out.ref_y[frm->pts] = std::move(y);
    }

    av_frame_free(&frm);
    av_packet_free(&pkt);
    avcodec_free_context(&ref);
    avformat_close_input(&fmt);
    return !out.samples.empty();
}

bool is_green_frame(const uint8_t *nv12, uint32_t w, uint32_t h, uint32_t bpl, uint32_t ah)
{
    double ysum = 0, usum = 0, vsum = 0;
    uint64_t yn = 0, uvn = 0;
    for (uint32_t y = 0; y < h; y += 4) {
        for (uint32_t x = 0; x < w; x += 4) {
            ysum += nv12[y * bpl + x];
            ++yn;
        }
    }
    const uint8_t *uv = nv12 + static_cast<size_t>(bpl) * ah;
    for (uint32_t y = 0; y < h / 2; y += 4) {
        for (uint32_t x = 0; x < w / 2; x += 4) {
            usum += uv[y * bpl + x * 2 + 0];
            vsum += uv[y * bpl + x * 2 + 1];
            ++uvn;
        }
    }
    return (ysum / yn < 5.0) && (usum / uvn < 40.0) && (vsum / uvn < 40.0);
}

double compute_luma_mae(const uint8_t *nv12, uint32_t bpl,
                        const std::vector<uint8_t> &ref_y, uint32_t w, uint32_t h)
{
    double err = 0.0;
    for (uint32_t y = 0; y < h; ++y)
        for (uint32_t x = 0; x < w; ++x)
            err += std::abs(int(nv12[y * bpl + x]) - int(ref_y[y * w + x]));
    return err / (double(w) * double(h));
}
} // namespace

int main()
{
    const std::string sd = PASSPORT_SIM_SD_DIR;
    const std::pair<const char *, const char *> clips[] = {
        { "ami_bframes", "assets/25阿米娅生日皮形态一/loop.mp4" },
        { "w_bframes",   "assets/W/loop.mp4" },
        { "elaina_nob",  "assets/elaina/loop.mp4" },
        { "grid_360x640","assets/grid_landscape_200/grid.mp4" },
    };

    H264StatelessDecoder dec;
    uint32_t sid = 1;
    int tested = 0;

    for (const auto &c : clips) {
        std::filesystem::path p = std::filesystem::path(sd) / std::filesystem::u8path(c.second);
        std::string u8 = p.u8string();
        if (!std::filesystem::exists(p)) {
            std::printf("SKIP %s (not found: %s)\n", c.first, u8.c_str());
            continue;
        }
        LoadedMp4 mp4;
        if (!load_mp4_and_ref(u8, 40, mp4)) {
            std::fprintf(stderr, "FAIL %s: load_mp4_and_ref(%s) failed\n", c.first, u8.c_str());
            return 1;
        }
        ++tested;

        uint32_t bpl = (static_cast<uint32_t>(mp4.width) + 31u) & ~31u;
        uint32_t ah = (static_cast<uint32_t>(mp4.height) + 31u) & ~31u;
        dec.reset(sid);

        int emitted = 0;
        double max_mae = 0.0;
        std::map<uint32_t, uint64_t> slot_ts;
        for (size_t i = 0; i < mp4.samples.size(); ++i) {
            sim_vdec_req_hdr_t hdr{};
            hdr.msg_type = 1;
            hdr.session_id = sid;
            hdr.seq = static_cast<uint32_t>(i + 1);
            hdr.cap_slot = static_cast<uint32_t>(i % 16);
            hdr.coded_w = static_cast<uint32_t>(mp4.width);
            hdr.coded_h = static_cast<uint32_t>(mp4.height);
            hdr.bpl = bpl;
            hdr.align_h = ah;
            hdr.ts_ns = mp4.samples[i].ts_ns;
            hdr.nal_size = static_cast<uint32_t>(mp4.samples[i].vcl_nal.size());
            hdr.ctrl_blob_size = sizeof(mp4.blob);
            slot_ts[hdr.cap_slot] = hdr.ts_ns;

            int rc = dec.decode_request(
                hdr, reinterpret_cast<const uint8_t *>(&mp4.blob), sizeof(mp4.blob),
                mp4.samples[i].vcl_nal.data(), mp4.samples[i].vcl_nal.size(),
                [&](uint32_t out_sid, uint32_t out_slot, uint32_t w, uint32_t h,
                    uint32_t out_bpl, const uint8_t *nv12, size_t len) {
                    (void)len;
                    ++emitted;
                    if (out_sid != sid || slot_ts.find(out_slot) == slot_ts.end()) {
                        std::fprintf(stderr, "FAIL %s @%zu: bad sid/slot (%u/%u)\n",
                                     c.first, i, out_sid, out_slot);
                        std::exit(1);
                    }
                    if (is_green_frame(nv12, w, h, out_bpl, ah)) {
                        std::fprintf(stderr, "FAIL %s @%zu: SOLID GREEN FRAME in slot %u!\n",
                                     c.first, i, out_slot);
                        std::exit(1);
                    }
                    auto it = mp4.ref_y.find(static_cast<int64_t>(slot_ts[out_slot]));
                    if (it != mp4.ref_y.end()) {
                        double mae = compute_luma_mae(nv12, out_bpl, it->second, w, h);
                        if (mae > max_mae) max_mae = mae;
                    }
                });
            CHECK(rc == 0, "decode_request returned 0");
        }
        /* Flush delayed frames at EOS (matching loop/stop) */
        dec.flush([&](uint32_t out_sid, uint32_t out_slot, uint32_t w, uint32_t h,
                      uint32_t out_bpl, const uint8_t *nv12, size_t len) {
            (void)len;
            ++emitted;
            if (out_sid != sid || is_green_frame(nv12, w, h, out_bpl, ah)) {
                std::fprintf(stderr, "FAIL %s flush: sid=%u green\n", c.first, out_sid);
                std::exit(1);
            }
            auto it = mp4.ref_y.find(static_cast<int64_t>(slot_ts[out_slot]));
            if (it != mp4.ref_y.end()) {
                double mae = compute_luma_mae(nv12, out_bpl, it->second, w, h);
                if (mae > max_mae) max_mae = mae;
            }
        });
        std::printf("  [%s] %dx%d b=%d emitted=%d/%zu max_luma_MAE=%.2f dropped=%llu\n",
                    c.first, mp4.width, mp4.height, dec.detected_bframes() ? 1 : 0,
                    emitted, mp4.samples.size(), max_mae,
                    static_cast<unsigned long long>(dec.dropped_unmapped()));
        CHECK(emitted == static_cast<int>(mp4.samples.size()), "100% of frames must emit (0 swallowed)");
        CHECK(max_mae < 6.0, "luma MAE vs standard FFmpeg must stay tiny (no wrong frame / flashback)");
        CHECK(dec.dropped_unmapped() == 0, "no unmapped frames");
        ++sid;
    }

    CHECK(tested > 0, "expected at least one MP4 clip in SD dir");

    /* VdecWorker multithreaded session-reset test */
    {
        std::filesystem::path p1 = std::filesystem::path(sd) / std::filesystem::u8path("assets/25阿米娅生日皮形态一/loop.mp4");
        if (std::filesystem::exists(p1)) {
            LoadedMp4 mp4;
            CHECK(load_mp4_and_ref(p1.u8string(), 10, mp4), "load worker clip");
            VdecWorker worker;
            std::atomic<int> sid1_frames{0}, sid2_frames{0}, done_cnt{0};
            worker.on_frame = [&](uint32_t out_sid, uint32_t, uint32_t, uint32_t, uint32_t, const uint8_t *, size_t) {
                if (out_sid == 1) ++sid1_frames;
                if (out_sid == 2) ++sid2_frames;
            };
            worker.on_done = [&](uint32_t, uint32_t, uint32_t) { ++done_cnt; };
            worker.start();

            uint32_t bpl = (static_cast<uint32_t>(mp4.width) + 31u) & ~31u;
            uint32_t ah = (static_cast<uint32_t>(mp4.height) + 31u) & ~31u;
            for (int s = 1; s <= 2; ++s) {
                worker.reset(static_cast<uint32_t>(s));
                for (size_t i = 0; i < 6; ++i) {
                    sim_vdec_req_hdr_t hdr{};
                    hdr.msg_type = 1;
                    hdr.session_id = static_cast<uint32_t>(s);
                    hdr.seq = static_cast<uint32_t>(i + 1);
                    hdr.cap_slot = static_cast<uint32_t>(i);
                    hdr.coded_w = static_cast<uint32_t>(mp4.width);
                    hdr.coded_h = static_cast<uint32_t>(mp4.height);
                    hdr.bpl = bpl;
                    hdr.align_h = ah;
                    hdr.ts_ns = mp4.samples[i].ts_ns;
                    hdr.nal_size = static_cast<uint32_t>(mp4.samples[i].vcl_nal.size());
                    hdr.ctrl_blob_size = sizeof(mp4.blob);
                    worker.enqueue(hdr, reinterpret_cast<const uint8_t *>(&mp4.blob), sizeof(mp4.blob),
                                   mp4.samples[i].vcl_nal.data(), mp4.samples[i].vcl_nal.size());
                }
            }
            while (done_cnt.load() < 12)
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            worker.stop();
            CHECK(sid2_frames.load() >= 4, "session 2 must decode B-frame stream cleanly after reset");
            std::printf("  [VdecWorker] sid1=%d sid2=%d done=%d\n",
                        sid1_frames.load(), sid2_frames.load(), done_cnt.load());
        }
    }

    std::printf("PASS: test_h264_stateless\n");
    return 0;
}
