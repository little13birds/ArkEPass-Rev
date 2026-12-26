#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>

/* TCP loopback bridge for QEMU's ttyAMA0 interactive serial console. */
class SerialBridge {
public:
    static constexpr uint16_t kDefaultPort = 17504u;

    SerialBridge();
    ~SerialBridge();

    bool start(uint16_t port = kDefaultPort);
    void stop();

    bool connected() const { return connected_.load(); }
    void send_raw(const void *data, size_t len);
    void send_line(const std::string &line);
    void send_ctrl_c();

    std::string snapshot_text() const;
    void clear();
    bool take_dirty();

private:
    void listen_loop(uint16_t port);
    void append_text(const char *data, size_t len);

    std::atomic<bool> running_{false};
    std::atomic<bool> connected_{false};
    std::atomic<bool> dirty_{false};
    std::thread th_;

    mutable std::mutex mu_;
    std::string log_;
    intptr_t sock_ = -1;
};
