#include "net_bridge.h"

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#pragma comment(lib, "ws2_32.lib")
using sock_t = SOCKET;
static constexpr sock_t kInvalidSock = INVALID_SOCKET;
static void close_sock(intptr_t s)
{
    if (s >= 0 && static_cast<sock_t>(s) != INVALID_SOCKET)
        closesocket(static_cast<sock_t>(s));
}
#endif

#include <chrono>
#include <cstring>
#include <vector>

namespace {
bool recv_all(sock_t s, void *buf, size_t n)
{
    uint8_t *p = static_cast<uint8_t *>(buf);
    size_t got = 0;
    while (got < n) {
        int r = recv(s, reinterpret_cast<char *>(p + got), static_cast<int>(n - got), 0);
        if (r <= 0) return false;
        got += static_cast<size_t>(r);
    }
    return true;
}

bool send_all(sock_t s, const void *buf, size_t n)
{
    const uint8_t *p = static_cast<const uint8_t *>(buf);
    size_t sent = 0;
    while (sent < n) {
        int r = send(s, reinterpret_cast<const char *>(p + sent), static_cast<int>(n - sent), 0);
        if (r <= 0) return false;
        sent += static_cast<size_t>(r);
    }
    return true;
}
} // namespace

NetBridge::NetBridge() = default;

NetBridge::~NetBridge()
{
    stop();
}

bool NetBridge::start(uint16_t base_port)
{
    if (running_.load()) return true;
#ifdef _WIN32
    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0)
        return false;
#endif
    const uint16_t kPorts[5] = {
        base_port ? static_cast<uint16_t>(base_port + 0) : static_cast<uint16_t>(EPAS_SIM_PORT_FB),
        base_port ? static_cast<uint16_t>(base_port + 1) : static_cast<uint16_t>(EPAS_SIM_PORT_CTRL),
        base_port ? static_cast<uint16_t>(base_port + 2) : static_cast<uint16_t>(EPAS_SIM_PORT_AUDIO),
        base_port ? static_cast<uint16_t>(base_port + 3) : static_cast<uint16_t>(EPAS_SIM_PORT_IMU),
        base_port ? static_cast<uint16_t>(base_port + 5) : static_cast<uint16_t>(EPAS_SIM_PORT_VIDEO),
    };
    running_.store(true);
    for (int i = 0; i < 5; ++i)
        threads_[i] = std::thread(&NetBridge::listen_loop, this, kPorts[i], i);
    return true;
}

void NetBridge::stop()
{
    if (!running_.exchange(false)) return;
    for (int i = 0; i < 5; ++i) {
        std::lock_guard<std::mutex> lock(tx_mu_[i]);
        close_sock(socks_[i]);
        socks_[i] = -1;
    }
    for (auto &t : threads_) {
        if (t.joinable()) t.join();
    }
#ifdef _WIN32
    WSACleanup();
#endif
}

bool NetBridge::send_packet(int ch, uint16_t type, const void *payload, uint32_t len)
{
    sim_pkt_hdr_t hdr{};
    hdr.magic = EPAS_SIM_MAGIC;
    hdr.type = type;
    hdr.flags = 0;
    hdr.len = len;
    std::lock_guard<std::mutex> lock(tx_mu_[ch]);
    if (socks_[ch] < 0) return false;
    sock_t s = static_cast<sock_t>(socks_[ch]);
    if (!send_all(s, &hdr, sizeof(hdr))) return false;
    if (len && payload && !send_all(s, payload, len)) return false;
    return true;
}

void NetBridge::send_key(uint16_t ev_key_code, bool pressed)
{
    if (!conn_[1].load()) return;
    sim_key_pkt_t pkt{};
    pkt.key_code = ev_key_code;
    pkt.value = pressed ? 1u : 0u;
    pkt.host_ts_ms = static_cast<uint32_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());
    (void)send_packet(1, SIM_MSG_CTRL_KEY, &pkt, sizeof(pkt));
}

void NetBridge::send_cmd(uint32_t cmd, uint32_t arg)
{
    if (!conn_[1].load()) return;
    sim_cmd_pkt_t pkt{ cmd, arg };
    (void)send_packet(1, SIM_MSG_CTRL_CMD, &pkt, sizeof(pkt));
}

void NetBridge::send_imu(const sim_imu_pkt_t &pkt)
{
    if (!conn_[3].load()) return;
    (void)send_packet(3, SIM_MSG_IMU_SAMPLE, &pkt, sizeof(pkt));
}

void NetBridge::send_audio_capture(const int16_t *samples, size_t frames, uint16_t channels)
{
    if (!conn_[2].load() || !samples || !frames) return;
    uint32_t bytes = static_cast<uint32_t>(frames * channels * sizeof(int16_t));
    (void)send_packet(2, SIM_MSG_AUDIO_CAP, samples, bytes);
}

void NetBridge::send_vdec_frame(uint32_t session_id, uint32_t slot,
                                uint32_t w, uint32_t h, uint32_t bpl,
                                const uint8_t *nv12, size_t len)
{
    if (!conn_[4].load() || !nv12 || !len) return;
    sim_vdec_reply_hdr_t rh{};
    rh.msg_type = 2u; /* SIM_VDEC_MSG_FRAME */
    rh.session_id = session_id;
    rh.seq_or_slot = slot;
    rh.status_or_w = w;
    rh.h = h;
    rh.bpl = bpl;
    rh.data_len = static_cast<uint32_t>(len);

    sim_pkt_hdr_t hdr{};
    hdr.magic = EPAS_SIM_MAGIC;
    hdr.type = SIM_MSG_VDEC_FRAME;
    hdr.flags = 0;
    hdr.len = static_cast<uint32_t>(sizeof(rh) + len);

    std::lock_guard<std::mutex> lock(tx_mu_[4]);
    if (socks_[4] < 0) return;
    sock_t s = static_cast<sock_t>(socks_[4]);
    (void)send_all(s, &hdr, sizeof(hdr));
    (void)send_all(s, &rh, sizeof(rh));
    (void)send_all(s, nv12, len);
}

void NetBridge::send_vdec_done(uint32_t session_id, uint32_t seq, uint32_t status)
{
    if (!conn_[4].load()) return;
    sim_vdec_reply_hdr_t rh{};
    rh.msg_type = 3u; /* SIM_VDEC_MSG_DONE */
    rh.session_id = session_id;
    rh.seq_or_slot = seq;
    rh.status_or_w = status;
    (void)send_packet(4, SIM_MSG_VDEC_DONE, &rh, sizeof(rh));
}

void NetBridge::listen_loop(uint16_t port, int channel)
{
    sock_t ls = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (ls == kInvalidSock) return;

    int opt = 1;
    setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char *>(&opt), sizeof(opt));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(ls, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) != 0 || listen(ls, 1) != 0) {
        closesocket(ls);
        return;
    }

    std::vector<uint8_t> buf;
    uint16_t audio_ch = 2u;
    uint16_t audio_bits = 16u;
    while (running_.load()) {
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(ls, &rfds);
        timeval tv{ 0, 100000 };
        if (select(0, &rfds, nullptr, nullptr, &tv) <= 0)
            continue;
        sock_t cs = accept(ls, nullptr, nullptr);
        if (cs == kInvalidSock) continue;
        int nodelay = 1;
        setsockopt(cs, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char *>(&nodelay), sizeof(nodelay));
        {
            std::lock_guard<std::mutex> lock(tx_mu_[channel]);
            socks_[channel] = static_cast<intptr_t>(cs);
        }
        conn_[channel].store(true);

        while (running_.load()) {
            sim_pkt_hdr_t hdr{};
            if (!recv_all(cs, &hdr, sizeof(hdr))) break;
            if (hdr.magic != EPAS_SIM_MAGIC || hdr.len > 8u * 1024u * 1024u) break;
            buf.resize(hdr.len);
            if (hdr.len && !recv_all(cs, buf.data(), hdr.len)) break;

            if (channel == 0) {
                if (hdr.type == SIM_MSG_FB_FRAME && hdr.len >= sizeof(sim_fb_hdr_t)) {
                    sim_fb_hdr_t fb{};
                    std::memcpy(&fb, buf.data(), sizeof(fb));
                    if (on_frame)
                        on_frame(fb, buf.data() + sizeof(fb), hdr.len - sizeof(fb));
                } else if (hdr.type == SIM_MSG_FB_RECT && hdr.len >= sizeof(sim_fb_rect_hdr_t)) {
                    sim_fb_rect_hdr_t fr{};
                    std::memcpy(&fr, buf.data(), sizeof(fr));
                    if (on_frame_rect)
                        on_frame_rect(fr, buf.data() + sizeof(fr), hdr.len - sizeof(fr));
                }
            } else if (channel == 2) {
                if (hdr.type == SIM_MSG_AUDIO_FMT && hdr.len >= sizeof(sim_audio_fmt_t)) {
                    sim_audio_fmt_t fmt{};
                    std::memcpy(&fmt, buf.data(), sizeof(fmt));
                    audio_ch = fmt.channels ? fmt.channels : 2u;
                    audio_bits = (fmt.bits == 24u || fmt.bits == 32u) ? fmt.bits : 16u;
                    if (on_audio_fmt) on_audio_fmt(fmt.sample_rate, audio_ch, audio_bits);
                } else if (hdr.type == SIM_MSG_AUDIO_PCM && hdr.len >= 2) {
                    if (on_audio)
                        on_audio(buf.data(), hdr.len, audio_ch, audio_bits);
                } else if (hdr.type == SIM_MSG_AUDIO_CAP_CTL && hdr.len >= sizeof(sim_audio_cap_ctl_t)) {
                    sim_audio_cap_ctl_t ctl{};
                    std::memcpy(&ctl, buf.data(), sizeof(ctl));
                    if (on_audio_cap_ctl) on_audio_cap_ctl(ctl);
                } else if (hdr.type == SIM_MSG_AUDIO_VOL && hdr.len >= sizeof(uint32_t)) {
                    uint32_t v = 0;
                    std::memcpy(&v, buf.data(), sizeof(v));
                    if (on_audio_vol) on_audio_vol(v);
                }
            } else if (channel == 4) {
                if (hdr.type == SIM_MSG_VDEC_RESET && hdr.len >= sizeof(sim_vdec_reset_pkt_t)) {
                    sim_vdec_reset_pkt_t rp{};
                    std::memcpy(&rp, buf.data(), sizeof(rp));
                    if (on_vdec_reset) on_vdec_reset(rp.session_id);
                } else if (hdr.type == SIM_MSG_VDEC_REQ && hdr.len >= sizeof(sim_vdec_req_hdr_t)) {
                    sim_vdec_req_hdr_t vh{};
                    std::memcpy(&vh, buf.data(), sizeof(vh));
                    size_t need = sizeof(vh) + vh.ctrl_blob_size + vh.nal_size;
                    if (hdr.len >= need && on_vdec_req) {
                        const uint8_t *ctrl = buf.data() + sizeof(vh);
                        const uint8_t *nal = ctrl + vh.ctrl_blob_size;
                        on_vdec_req(vh, ctrl, vh.ctrl_blob_size, nal, vh.nal_size);
                    }
                }
            }
        }

        conn_[channel].store(false);
        {
            std::lock_guard<std::mutex> lock(tx_mu_[channel]);
            close_sock(socks_[channel]);
            socks_[channel] = -1;
        }
    }
    closesocket(ls);
}
