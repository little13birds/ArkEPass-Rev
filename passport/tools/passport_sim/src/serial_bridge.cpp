#include "serial_bridge.h"

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
using sock_t = SOCKET;
static constexpr sock_t kInvalidSock = INVALID_SOCKET;
static void close_serial_sock(intptr_t s)
{
    if (s >= 0 && static_cast<sock_t>(s) != INVALID_SOCKET)
        closesocket(static_cast<sock_t>(s));
}
#endif

#include <cstring>

namespace {
constexpr size_t kMaxLogBytes = 128u * 1024u;
}

SerialBridge::SerialBridge() = default;

SerialBridge::~SerialBridge()
{
    stop();
}

bool SerialBridge::start(uint16_t port)
{
    if (running_.load()) return true;
#ifdef _WIN32
    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0)
        return false;
#endif
    running_.store(true);
    th_ = std::thread(&SerialBridge::listen_loop, this, port);
    return true;
}

void SerialBridge::stop()
{
    if (!running_.exchange(false)) return;
    {
        std::lock_guard<std::mutex> lock(mu_);
        close_serial_sock(sock_);
        sock_ = -1;
    }
    if (th_.joinable()) th_.join();
#ifdef _WIN32
    WSACleanup();
#endif
}

void SerialBridge::send_raw(const void *data, size_t len)
{
    if (!data || !len) return;
    std::lock_guard<std::mutex> lock(mu_);
    if (sock_ < 0) return;
    sock_t s = static_cast<sock_t>(sock_);
    const char *p = static_cast<const char *>(data);
    size_t sent = 0;
    while (sent < len) {
        int r = send(s, p + sent, static_cast<int>(len - sent), 0);
        if (r <= 0) break;
        sent += static_cast<size_t>(r);
    }
}

void SerialBridge::send_line(const std::string &line)
{
    std::string out = line + "\r\n";
    send_raw(out.data(), out.size());
}

void SerialBridge::send_ctrl_c()
{
    const char c = 0x03;
    send_raw(&c, 1);
}

std::string SerialBridge::snapshot_text() const
{
    std::lock_guard<std::mutex> lock(mu_);
    return log_;
}

void SerialBridge::clear()
{
    std::lock_guard<std::mutex> lock(mu_);
    log_.clear();
    dirty_.store(true);
}

bool SerialBridge::take_dirty()
{
    return dirty_.exchange(false);
}

void SerialBridge::append_text(const char *data, size_t len)
{
    std::lock_guard<std::mutex> lock(mu_);
    /* Strip bare ANSI CSI escape sequences and \r so ImGui text stays clean. */
    for (size_t i = 0; i < len; ++i) {
        unsigned char c = static_cast<unsigned char>(data[i]);
        if (c == '\r') continue;
        if (c == 0x1b && i + 1 < len && data[i + 1] == '[') {
            i += 2;
            while (i < len && !(data[i] >= '@' && data[i] <= '~'))
                ++i;
            continue;
        }
        if (c == '\n' || c == '\t' || (c >= 0x20 && c != 0x7f) || c >= 0x80)
            log_.push_back(static_cast<char>(c));
    }
    if (log_.size() > kMaxLogBytes)
        log_.erase(0, log_.size() - kMaxLogBytes);
    dirty_.store(true);
}

void SerialBridge::listen_loop(uint16_t port)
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

    char buf[4096];
    while (running_.load()) {
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(ls, &rfds);
        timeval tv{0, 100000};
        if (select(0, &rfds, nullptr, nullptr, &tv) <= 0)
            continue;
        sock_t cs = accept(ls, nullptr, nullptr);
        if (cs == kInvalidSock) continue;
        {
            std::lock_guard<std::mutex> lock(mu_);
            sock_ = static_cast<intptr_t>(cs);
        }
        connected_.store(true);

        while (running_.load()) {
            int r = recv(cs, buf, sizeof(buf), 0);
            if (r <= 0) break;
            append_text(buf, static_cast<size_t>(r));
        }

        connected_.store(false);
        {
            std::lock_guard<std::mutex> lock(mu_);
            close_serial_sock(sock_);
            sock_ = -1;
        }
    }
    closesocket(ls);
}
