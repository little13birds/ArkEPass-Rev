#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include "imu_model.h"
#include "net_bridge.h"
#include "serial_bridge.h"
#include "sim_protocol.h"
#include "vdec_worker.h"

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;

struct CaptureCtx {
    std::string qemu_exe;
    std::string zimage;
    std::string rootfs;
    std::string sd_img;
    std::string script_path;
    uint16_t base_port = 18700u;

    std::mutex fb_mu;
    std::vector<uint8_t> fb_rgb; /* 360*640*3 RGB888 */
    uint32_t fb_seq = 0;
    uint8_t bl_power = 0;

    std::mutex imu_mu;
    ImuModel imu;
    glm::quat target_rot{1.0f, 0.0f, 0.0f, 0.0f};
    std::atomic<bool> imu_run{false};
    std::thread imu_th;

    NetBridge net;
    SerialBridge serial;
    VdecWorker vdec;

    std::atomic<uint64_t> vdec_frames{0};
    std::atomic<uint64_t> audio_bytes{0};
    std::atomic<uint32_t> audio_rate{48000u};
    std::string serial_accum;

    HANDLE qemu_proc = nullptr;
};

static uint64_t now_ms()
{
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            Clock::now().time_since_epoch()).count());
}

static void sleep_ms(int ms)
{
    if (ms > 0)
        std::this_thread::sleep_for(std::chrono::milliseconds(ms));
}

static std::string trim(const std::string &s)
{
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

static float mean_abs_diff(const std::vector<uint8_t> &a, const std::vector<uint8_t> &b)
{
    if (a.size() != b.size() || a.empty()) return 255.0f;
    uint64_t sum = 0;
    const size_t n = a.size();
    /* Subsample every 4th byte for fast stability polling while catching small cursor/UI diffs */
    size_t cnt = 0;
    for (size_t i = 0; i < n; i += 4) {
        int d = static_cast<int>(a[i]) - static_cast<int>(b[i]);
        sum += static_cast<uint64_t>(d < 0 ? -d : d);
        ++cnt;
    }
    return cnt ? static_cast<float>(sum) / static_cast<float>(cnt) : 0.0f;
}

static float mean_luma(const std::vector<uint8_t> &rgb)
{
    if (rgb.empty()) return 0.0f;
    uint64_t sum = 0;
    size_t px = rgb.size() / 3;
    for (size_t i = 0; i < px; i += 8) {
        sum += static_cast<uint64_t>(rgb[i * 3 + 0]) * 30u +
               static_cast<uint64_t>(rgb[i * 3 + 1]) * 59u +
               static_cast<uint64_t>(rgb[i * 3 + 2]) * 11u;
    }
    size_t cnt = (px + 7) / 8;
    return cnt ? static_cast<float>(sum) / static_cast<float>(cnt * 100u) : 0.0f;
}

static std::vector<uint8_t> snap_fb(CaptureCtx &ctx, uint32_t *out_seq = nullptr)
{
    std::lock_guard<std::mutex> lock(ctx.fb_mu);
    if (out_seq) *out_seq = ctx.fb_seq;
    return ctx.fb_rgb;
}

static bool write_ppm_rgb(const std::string &path, const std::vector<uint8_t> &rgb)
{
    std::filesystem::path p(path);
    if (p.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(p.parent_path(), ec);
    }
    std::string tmp = path + ".tmp";
    FILE *f = std::fopen(tmp.c_str(), "wb");
    if (!f) return false;
    std::fprintf(f, "P6\n%d %d\n255\n", EPAS_DISP_W, EPAS_DISP_H);
    std::fwrite(rgb.data(), 1, rgb.size(), f);
    std::fflush(f);
    std::fclose(f);
    std::error_code ec;
    std::filesystem::rename(tmp, path, ec);
    if (ec) {
        std::filesystem::remove(path, ec);
        ec.clear();
        std::filesystem::rename(tmp, path, ec);
    }
    return !ec;
}

static uint16_t parse_ev_key(const std::string &tok)
{
    if (tok == "1" || tok == "UP") return EPAS_EV_KEY_1;
    if (tok == "2" || tok == "DOWN") return EPAS_EV_KEY_2;
    if (tok == "3" || tok == "OK" || tok == "ENTER") return EPAS_EV_KEY_3;
    if (tok == "4" || tok == "BACK" || tok == "ESC") return EPAS_EV_KEY_4;
    if (tok == "0" || tok == "5" || tok == "PWR") return EPAS_EV_KEY_0;
    return 0;
}

static void poll_serial_buf(CaptureCtx &ctx)
{
    if (ctx.serial.take_dirty())
        ctx.serial_accum = ctx.serial.snapshot_text();
}

static bool wait_for_change(CaptureCtx &ctx, const std::vector<uint8_t> &base,
                            int timeout_ms, float thresh = 1.2f)
{
    uint64_t end = now_ms() + static_cast<uint64_t>(timeout_ms);
    while (now_ms() < end) {
        auto cur = snap_fb(ctx);
        if (mean_abs_diff(base, cur) >= thresh)
            return true;
        sleep_ms(40);
    }
    return false;
}

static void wait_for_stable(CaptureCtx &ctx, int stable_ms, int max_ms, float thresh = 0.6f)
{
    uint64_t start = now_ms();
    uint64_t end = start + static_cast<uint64_t>(max_ms);
    uint64_t stable_since = start;
    auto prev = snap_fb(ctx);
    while (now_ms() < end) {
        sleep_ms(50);
        auto cur = snap_fb(ctx);
        float d = mean_abs_diff(prev, cur);
        if (d > thresh) {
            stable_since = now_ms();
            prev = std::move(cur);
        } else if (now_ms() - stable_since >= static_cast<uint64_t>(stable_ms)) {
            return;
        }
    }
}

static bool start_qemu(CaptureCtx &ctx)
{
    std::string qemu_exe = std::filesystem::absolute(ctx.qemu_exe).string();
    std::string zimage = std::filesystem::absolute(ctx.zimage).string();
    std::string rootfs = std::filesystem::absolute(ctx.rootfs).string();
    std::string sd_arg;
    if (!ctx.sd_img.empty()) {
        std::string sd_img = std::filesystem::absolute(ctx.sd_img).string();
        sd_arg = " -drive file=\"" + sd_img + "\",if=none,format=raw,cache=writethrough,id=sd"
                 " -device virtio-blk-device,drive=sd";
    }
    uint16_t p_fb  = ctx.base_port;
    uint16_t p_ctl = ctx.base_port + 1;
    uint16_t p_aud = ctx.base_port + 2;
    uint16_t p_imu = ctx.base_port + 3;
    uint16_t p_ser = ctx.base_port + 4;
    uint16_t p_vid = ctx.base_port + 5;

    std::string cmd = "\"" + qemu_exe + "\" -M virt -accel tcg,thread=multi,tb-size=512"
        " -smp 4 -cpu cortex-a15 -m 512M -nographic"
        " -kernel \"" + zimage + "\""
        + sd_arg +
        " -drive file=\"" + rootfs + "\",if=none,format=raw,cache=writethrough,id=rfs"
        " -device virtio-blk-device,drive=rfs"
        " -chardev socket,id=con,host=127.0.0.1,port=" + std::to_string(p_ser) + ",nodelay=on -serial chardev:con"
        " -device virtio-serial-device"
        " -chardev socket,id=fb,host=127.0.0.1,port=" + std::to_string(p_fb) + ",nodelay=on -device virtserialport,chardev=fb,name=sim.fb"
        " -chardev socket,id=ctrl,host=127.0.0.1,port=" + std::to_string(p_ctl) + ",nodelay=on -device virtserialport,chardev=ctrl,name=sim.ctrl"
        " -chardev socket,id=aud,host=127.0.0.1,port=" + std::to_string(p_aud) + ",nodelay=on -device virtserialport,chardev=aud,name=sim.audio"
        " -chardev socket,id=imu,host=127.0.0.1,port=" + std::to_string(p_imu) + ",nodelay=on -device virtserialport,chardev=imu,name=sim.imu"
        " -chardev socket,id=vid,host=127.0.0.1,port=" + std::to_string(p_vid) + ",nodelay=on -device virtserialport,chardev=vid,name=sim.video"
        " -append \"console=ttyAMA0 root=/dev/vda rw rootwait\""
        " -no-reboot";

    STARTUPINFOA si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    std::vector<char> cmd_mut(cmd.begin(), cmd.end());
    cmd_mut.push_back('\0');
    std::string qemu_dir = std::filesystem::path(ctx.qemu_exe).parent_path().string();
    if (!CreateProcessA(nullptr, cmd_mut.data(), nullptr, nullptr, FALSE,
                        CREATE_NO_WINDOW, nullptr,
                        qemu_dir.empty() ? nullptr : qemu_dir.c_str(), &si, &pi)) {
        std::fprintf(stderr, "CreateProcess failed: err=%lu\n", GetLastError());
        return false;
    }
    CloseHandle(pi.hThread);
    ctx.qemu_proc = pi.hProcess;
    return true;
}

static void stop_qemu(CaptureCtx &ctx)
{
    if (!ctx.qemu_proc) return;
    if (ctx.net.ctrl_connected()) {
        ctx.net.send_cmd(SIM_CMD_POWEROFF);
        if (WaitForSingleObject(ctx.qemu_proc, 8000) == WAIT_OBJECT_0) {
            CloseHandle(ctx.qemu_proc);
            ctx.qemu_proc = nullptr;
            std::printf("POWEROFF clean\n");
            return;
        }
    }
    TerminateProcess(ctx.qemu_proc, 0);
    WaitForSingleObject(ctx.qemu_proc, 2000);
    CloseHandle(ctx.qemu_proc);
    ctx.qemu_proc = nullptr;
    std::fprintf(stderr, "WARN: QEMU did not exit on POWEROFF, terminated.\n");
}

static bool run_script(CaptureCtx &ctx)
{
    std::ifstream in(ctx.script_path);
    if (!in) {
        std::fprintf(stderr, "Cannot open script: %s\n", ctx.script_path.c_str());
        return false;
    }
    std::string line;
    int lineno = 0;
    while (std::getline(in, line)) {
        ++lineno;
        std::string t = trim(line);
        if (t.empty() || t[0] == '#') continue;
        std::istringstream iss(t);
        std::string op;
        iss >> op;

        if (op == "wait_boot") {
            int timeout_ms = 35000;
            iss >> timeout_ms;
            uint64_t end = now_ms() + static_cast<uint64_t>(timeout_ms);
            bool ok = false;
            while (now_ms() < end) {
                uint32_t seq = 0;
                (void)snap_fb(ctx, &seq);
                if (ctx.net.fb_connected() && ctx.net.ctrl_connected() &&
                    ctx.net.imu_connected() && ctx.net.video_connected() && seq >= 2) {
                    ok = true;
                    break;
                }
                sleep_ms(100);
            }
            if (!ok) {
                std::fprintf(stderr, "L%d wait_boot TIMEOUT fb=%d ctrl=%d imu=%d vid=%d seq=%u\n",
                             lineno, ctx.net.fb_connected(), ctx.net.ctrl_connected(),
                             ctx.net.imu_connected(), ctx.net.video_connected(), ctx.fb_seq);
                return false;
            }
            std::printf("BOOT_READY seq=%u vdec=%llu aud_kb=%llu\n",
                        ctx.fb_seq,
                        static_cast<unsigned long long>(ctx.vdec_frames.load()),
                        static_cast<unsigned long long>(ctx.audio_bytes.load() / 1024u));
        } else if (op == "wait_vdec") {
            int min_frames = 10, timeout_ms = 20000;
            iss >> min_frames >> timeout_ms;
            uint64_t end = now_ms() + static_cast<uint64_t>(timeout_ms);
            while (now_ms() < end && ctx.vdec_frames.load() < static_cast<uint64_t>(min_frames))
                sleep_ms(50);
            std::printf("VDEC_COUNT=%llu\n", static_cast<unsigned long long>(ctx.vdec_frames.load()));
        } else if (op == "wait_nonblack") {
            float min_l = 8.0f;
            int timeout_ms = 15000;
            iss >> min_l >> timeout_ms;
            uint64_t end = now_ms() + static_cast<uint64_t>(timeout_ms);
            while (now_ms() < end) {
                if (mean_luma(snap_fb(ctx)) >= min_l) break;
                sleep_ms(80);
            }
        } else if (op == "wait_ms") {
            int ms = 100;
            iss >> ms;
            sleep_ms(ms);
        } else if (op == "wait_stable") {
            int stable_ms = 400, max_ms = 5000;
            iss >> stable_ms >> max_ms;
            wait_for_stable(ctx, stable_ms, max_ms);
        } else if (op == "key") {
            std::string ktok;
            int hold_ms = 90, after_ms = 300;
            iss >> ktok >> hold_ms >> after_ms;
            uint16_t ev = parse_ev_key(ktok);
            if (!ev) {
                std::fprintf(stderr, "L%d bad key: %s\n", lineno, ktok.c_str());
                return false;
            }
            ctx.net.send_key(ev, true);
            sleep_ms(hold_ms);
            ctx.net.send_key(ev, false);
            sleep_ms(after_ms);
        } else if (op == "key_down" || op == "key_up") {
            std::string ktok;
            int after_ms = 120;
            iss >> ktok >> after_ms;
            uint16_t ev = parse_ev_key(ktok);
            if (!ev) {
                std::fprintf(stderr, "L%d bad key: %s\n", lineno, ktok.c_str());
                return false;
            }
            ctx.net.send_key(ev, op == "key_down");
            sleep_ms(after_ms);
        } else if (op == "key_wait") {
            std::string ktok;
            int hold_ms = 90, change_ms = 2500, stable_ms = 400;
            iss >> ktok >> hold_ms >> change_ms >> stable_ms;
            uint16_t ev = parse_ev_key(ktok);
            if (!ev) {
                std::fprintf(stderr, "L%d bad key: %s\n", lineno, ktok.c_str());
                return false;
            }
            auto base = snap_fb(ctx);
            ctx.net.send_key(ev, true);
            sleep_ms(hold_ms);
            ctx.net.send_key(ev, false);
            (void)wait_for_change(ctx, base, change_ms);
            wait_for_stable(ctx, stable_ms, 4000);
        } else if (op == "imu") {
            float pitch = 0, roll = 0, yaw = 0;
            iss >> pitch >> roll >> yaw;
            glm::vec3 rad{glm::radians(pitch), glm::radians(roll), glm::radians(yaw)};
            std::lock_guard<std::mutex> lock(ctx.imu_mu);
            ctx.target_rot = glm::quat(rad);
        } else if (op == "imu_reset") {
            std::lock_guard<std::mutex> lock(ctx.imu_mu);
            ctx.target_rot = glm::quat{1.0f, 0.0f, 0.0f, 0.0f};
        } else if (op == "serial") {
            std::string cmd;
            std::getline(iss, cmd);
            cmd = trim(cmd);
            ctx.serial.send_line(cmd);
            std::printf("SERIAL_TX: %s\n", cmd.c_str());
        } else if (op == "serial_clear") {
            ctx.serial.clear();
            ctx.serial_accum.clear();
        } else if (op == "serial_print") {
            int ms = 200;
            iss >> ms;
            sleep_ms(ms);
            poll_serial_buf(ctx);
            size_t tail = ctx.serial_accum.size() > 2500 ? ctx.serial_accum.size() - 2500 : 0;
            std::printf("SERIAL_OUT:\n%s\n=== END_SERIAL ===\n", ctx.serial_accum.c_str() + tail);
        } else if (op == "wait_serial") {
            std::string marker;
            int timeout_ms = 10000;
            iss >> marker >> timeout_ms;
            uint64_t end = now_ms() + static_cast<uint64_t>(timeout_ms);
            bool found = false;
            while (now_ms() < end) {
                poll_serial_buf(ctx);
                if (ctx.serial_accum.find(marker) != std::string::npos) {
                    found = true;
                    break;
                }
                sleep_ms(60);
            }
            if (!found) {
                std::fprintf(stderr, "L%d wait_serial TIMEOUT marker=%s\n", lineno, marker.c_str());
                return false;
            }
        } else if (op == "shot") {
            std::string path;
            std::getline(iss, path);
            path = trim(path);
            uint32_t seq = 0;
            auto rgb = snap_fb(ctx, &seq);
            float lum = mean_luma(rgb);
            if (!write_ppm_rgb(path, rgb)) {
                std::fprintf(stderr, "L%d shot FAILED: %s\n", lineno, path.c_str());
                return false;
            }
            std::printf("SHOT %s seq=%u luma=%.1f vdec=%llu aud_kb=%llu\n",
                        path.c_str(), seq, lum,
                        static_cast<unsigned long long>(ctx.vdec_frames.load()),
                        static_cast<unsigned long long>(ctx.audio_bytes.load() / 1024u));
            std::fflush(stdout);
        } else if (op == "poweroff") {
            break;
        } else {
            std::fprintf(stderr, "L%d unknown op: %s\n", lineno, op.c_str());
            return false;
        }
    }
    return true;
}

} // namespace

int main(int argc, char **argv)
{
    CaptureCtx ctx;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--qemu" && i + 1 < argc) ctx.qemu_exe = argv[++i];
        else if (a == "--zimage" && i + 1 < argc) ctx.zimage = argv[++i];
        else if (a == "--rootfs" && i + 1 < argc) ctx.rootfs = argv[++i];
        else if (a == "--sd-img" && i + 1 < argc) ctx.sd_img = argv[++i];
        else if (a == "--script" && i + 1 < argc) ctx.script_path = argv[++i];
        else if (a == "--base-port" && i + 1 < argc) ctx.base_port = static_cast<uint16_t>(std::atoi(argv[++i]));
        else {
            std::fprintf(stderr, "Unknown arg: %s\n", a.c_str());
            return 2;
        }
    }
    if (ctx.qemu_exe.empty() || ctx.zimage.empty() || ctx.rootfs.empty() || ctx.script_path.empty()) {
        std::fprintf(stderr,
                     "Usage: %s --qemu EXE --zimage IMG --rootfs EXT4 [--sd-img IMG] --script FILE [--base-port N]\n",
                     argv[0]);
        return 2;
    }

    ctx.fb_rgb.assign(static_cast<size_t>(EPAS_DISP_W * EPAS_DISP_H * 3), 0);
    ctx.imu.spring_back = false;
    ctx.imu.inject_noise = false;

    ctx.net.on_frame = [&](const sim_fb_hdr_t &hdr, const uint8_t *payload, size_t len) {
        if (hdr.w != EPAS_DISP_W || hdr.h != EPAS_DISP_H || hdr.fmt != 0 ||
            len < static_cast<size_t>(EPAS_DISP_W * EPAS_DISP_H * 4))
            return;
        std::lock_guard<std::mutex> lock(ctx.fb_mu);
        ctx.bl_power = hdr.bl_power;
        for (size_t i = 0; i < static_cast<size_t>(EPAS_DISP_W * EPAS_DISP_H); ++i) {
            ctx.fb_rgb[i * 3 + 0] = payload[i * 4 + 2];
            ctx.fb_rgb[i * 3 + 1] = payload[i * 4 + 1];
            ctx.fb_rgb[i * 3 + 2] = payload[i * 4 + 0];
        }
        ctx.fb_seq = hdr.seq;
    };
    ctx.net.on_frame_rect = [&](const sim_fb_rect_hdr_t &hdr, const uint8_t *payload, size_t len) {
        if (hdr.w == 0 || hdr.h == 0 || hdr.x + hdr.w > EPAS_DISP_W || hdr.y + hdr.h > EPAS_DISP_H)
            return;
        if (hdr.fmt != 0 || len < static_cast<size_t>(hdr.w) * hdr.h * 4u)
            return;
        std::lock_guard<std::mutex> lock(ctx.fb_mu);
        ctx.bl_power = hdr.bl_power;
        for (uint16_t y = 0; y < hdr.h; ++y) {
            const uint8_t *src = payload + static_cast<size_t>(y) * hdr.w * 4u;
            uint8_t *dst = ctx.fb_rgb.data() + static_cast<size_t>(hdr.y + y) * EPAS_DISP_W * 3u +
                           static_cast<size_t>(hdr.x) * 3u;
            for (uint16_t x = 0; x < hdr.w; ++x) {
                dst[x * 3 + 0] = src[x * 4 + 2];
                dst[x * 3 + 1] = src[x * 4 + 1];
                dst[x * 3 + 2] = src[x * 4 + 0];
            }
        }
        ctx.fb_seq = hdr.seq;
    };
    ctx.net.on_audio_fmt = [&](uint32_t rate, uint16_t, uint16_t) {
        ctx.audio_rate.store(rate ? rate : 48000u);
    };
    ctx.net.on_audio = [&](const uint8_t *, size_t bytes, uint16_t, uint16_t) {
        ctx.audio_bytes.fetch_add(bytes, std::memory_order_relaxed);
    };
    ctx.vdec.on_frame = [&](uint32_t sid, uint32_t slot, uint32_t w, uint32_t h,
                            uint32_t bpl, const uint8_t *nv12, size_t nv12_len) {
        ctx.net.send_vdec_frame(sid, slot, w, h, bpl, nv12, nv12_len);
        ctx.vdec_frames.fetch_add(1u, std::memory_order_relaxed);
    };
    ctx.vdec.on_done = [&](uint32_t sid, uint32_t seq, uint32_t status) {
        ctx.net.send_vdec_done(sid, seq, status);
    };
    ctx.vdec.start();
    ctx.net.on_vdec_reset = [&](uint32_t sid) { ctx.vdec.reset(sid); };
    ctx.net.on_vdec_req = [&](const sim_vdec_req_hdr_t &hdr,
                              const uint8_t *ctrl, size_t ctrl_len,
                              const uint8_t *nal, size_t nal_len) {
        ctx.vdec.enqueue(hdr, ctrl, ctrl_len, nal, nal_len);
    };

    if (!ctx.net.start(ctx.base_port)) {
        std::fprintf(stderr, "NetBridge failed to start on base port %u\n", ctx.base_port);
        return 1;
    }
    if (!ctx.serial.start(static_cast<uint16_t>(ctx.base_port + 4))) {
        std::fprintf(stderr, "SerialBridge failed to start\n");
        ctx.net.stop();
        return 1;
    }

    ctx.imu_run.store(true);
    ctx.imu_th = std::thread([&]() {
        auto last = Clock::now();
        while (ctx.imu_run.load()) {
            sleep_ms(20);
            auto now = Clock::now();
            uint32_t dt_us = static_cast<uint32_t>(std::clamp<long long>(
                std::chrono::duration_cast<std::chrono::microseconds>(now - last).count(),
                1000LL, 100000LL));
            last = now;
            if (!ctx.net.imu_connected()) continue;
            sim_imu_pkt_t pkt{};
            {
                std::lock_guard<std::mutex> lock(ctx.imu_mu);
                ctx.imu.rotation = glm::normalize(glm::slerp(ctx.imu.rotation, ctx.target_rot, 0.28f));
                pkt = ctx.imu.sample_delta_packet(dt_us);
            }
            ctx.net.send_imu(pkt);
        }
    });

    bool ok = false;
    if (start_qemu(ctx)) {
        ok = run_script(ctx);
        stop_qemu(ctx);
    }

    ctx.imu_run.store(false);
    if (ctx.imu_th.joinable()) ctx.imu_th.join();
    ctx.serial.stop();
    ctx.net.stop();
    ctx.vdec.stop();
    return ok ? 0 : 1;
}
