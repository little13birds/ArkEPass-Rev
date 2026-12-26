#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include "audio_bridge.h"
#include "gl_mini.h"
#include "imu_model.h"
#include "mouse_imu_solver.h"
#include "net_bridge.h"
#include "serial_bridge.h"
#include "sim_protocol.h"
#include "vdec_worker.h"
#include "viewport_3d.h"

#include <SDL.h>
#include <imgui.h>
#include <imgui_impl_opengl3.h>
#include <imgui_impl_sdl2.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string>
#include <vector>

#ifndef PASSPORT_SIM_ASSETS_DIR
#define PASSPORT_SIM_ASSETS_DIR "assets"
#endif

namespace {

struct AppState {
    std::string sd_root;
    std::string assets_dir = PASSPORT_SIM_ASSETS_DIR;
    std::string screenshot_path;
    int screenshot_frames = 0;

    /* 0..3 = KEY_1..KEY_4, 4 = KEY_0 (PWR) */
    bool key_down[5]{};
    bool kbd_down[5]{};
    bool btn_prev[5]{};
    uint32_t key_down_ms[5]{};
    bool pwr_long_fired = false;
    bool screen_on = true;

    std::mutex fb_mu;
    std::vector<uint8_t> fb_rgba;
    std::vector<uint8_t> fb_rect_stage;
    bool fb_dirty = true;
    bool fb_full_dirty = true;
    int dirty_x0 = 0, dirty_y0 = 0, dirty_x1 = EPAS_DISP_W, dirty_y1 = EPAS_DISP_H;
    uint32_t fb_seq = 0;

    ImuModel imu;
    MouseImuSolver mouse_imu;
    Viewport3D vp3d;
    AudioBridge audio;
    NetBridge net;
    SerialBridge serial;
    VdecWorker vdec;
    std::atomic<uint32_t> vdec_frames{0};
    std::atomic<uint64_t> audio_pkts{0};

    bool mouse_imu_locked = false;
    bool mouse_lock_skip_first = false;
    bool mouse_moved_this_frame = false;
    std::chrono::steady_clock::time_point last_imu_tx_tp{};
    ImVec2 last_disp_pos{0.0f, 0.0f};
    ImVec2 last_disp_size{static_cast<float>(EPAS_DISP_W), static_cast<float>(EPAS_DISP_H)};
    SDL_Window *win = nullptr;

    bool show_board_axes = true;
    bool show_sensor_axes = true;
    bool show_serial = false;
    bool serial_autoscroll = true;
    bool serial_focus_input = false;
    char serial_cmd[256]{};
    std::string serial_cached;

    bool wait_qemu_shot = false;
    int init_preset = -1;
    bool use_cad_mesh = true;
    bool auto_qemu = true;
    void *qemu_proc = nullptr;
    bool dragging_rot = false;
    bool dragging_pan = false;
    float audio_vol = 0.25f;
    bool cap_active_guest = false;
    char status_msg[160] = "Starting...";
};

#ifdef _WIN32
std::string get_exe_dir()
{
    char buf[MAX_PATH]{};
    DWORD n = GetModuleFileNameA(nullptr, buf, MAX_PATH);
    if (n > 0 && n < MAX_PATH) {
        std::filesystem::path p(buf);
        return p.parent_path().string();
    }
    return ".";
}

std::string find_qemu_exe()
{
    if (const char *env = std::getenv("PASSPORT_SIM_QEMU")) {
        std::error_code ec;
        if (*env && std::filesystem::exists(env, ec))
            return env;
    }
    std::filesystem::path exe_dir = get_exe_dir();
    std::vector<std::string> candidates = {
        (exe_dir / "runtime" / "qemu" / "qemu-system-arm.exe").string(),
        (exe_dir / ".." / ".." / ".." / "tools" / "passport_sim" / "runtime" / "qemu" / "qemu-system-arm.exe").string(),
        "C:\\Program Files\\qemu\\qemu-system-arm.exe",
        "C:\\Program Files (x86)\\qemu\\qemu-system-arm.exe",
    };
    for (const std::string &c : candidates) {
        std::error_code ec;
        if (std::filesystem::exists(c, ec))
            return c;
    }
    char buf[MAX_PATH]{};
    DWORD n = SearchPathA(nullptr, "qemu-system-arm.exe", nullptr, MAX_PATH, buf, nullptr);
    if (n > 0 && n < MAX_PATH)
        return buf;
    return "";
}

std::string find_qemu_dist_dir()
{
    if (const char *env = std::getenv("PASSPORT_SIM_QEMU_DIR")) {
        std::error_code ec;
        if (*env && std::filesystem::exists(std::filesystem::path(env) / "zImage", ec))
            return env;
    }
    std::filesystem::path exe_dir = get_exe_dir();
    std::vector<std::filesystem::path> candidates = {
        exe_dir / "qemu",
        exe_dir / ".." / ".." / "qemu",
    };
    for (const auto &dir : candidates) {
        std::error_code ec;
        if (std::filesystem::exists(dir / "zImage", ec) &&
            std::filesystem::exists(dir / "qemu-rootfs.ext4", ec))
            return dir.string();
    }
    return (exe_dir / "qemu").string();
}

void stop_qemu(AppState &st)
{
    if (st.qemu_proc) {
        HANDLE h = static_cast<HANDLE>(st.qemu_proc);
        /* Ask guest to stop app, unmount /sd, and power off via init so FAT32/ext4 stay clean */
        if (st.net.ctrl_connected()) {
            st.net.send_cmd(SIM_CMD_POWEROFF);
            if (WaitForSingleObject(h, 6000) == WAIT_OBJECT_0) {
                CloseHandle(h);
                st.qemu_proc = nullptr;
                return;
            }
        }
        TerminateProcess(h, 0);
        WaitForSingleObject(h, 2000);
        CloseHandle(h);
        st.qemu_proc = nullptr;
    }
}

bool start_qemu(AppState &st)
{
    stop_qemu(st);
    std::string qemu = find_qemu_exe();
    if (qemu.empty()) {
        std::snprintf(st.status_msg, sizeof(st.status_msg),
                      "qemu-system-arm.exe missing (put in runtime/qemu)");
        return false;
    }
    std::string dist = find_qemu_dist_dir();
    std::string zimage = (std::filesystem::path(dist) / "zImage").string();
    std::string rootfs = (std::filesystem::path(dist) / "qemu-rootfs.ext4").string();
    std::error_code ec;
    if (!std::filesystem::exists(zimage, ec) || !std::filesystem::exists(rootfs, ec)) {
        std::snprintf(st.status_msg, sizeof(st.status_msg),
                      "Missing zImage/qemu-rootfs.ext4 in %s", dist.c_str());
        return false;
    }

    std::string sd_arg;
    std::filesystem::path sd_img = std::filesystem::path(dist) / "sim_sd.img";
    if (!std::filesystem::exists(sd_img, ec))
        sd_img = std::filesystem::path(get_exe_dir()) / "sim_sd.img";
    if (std::filesystem::exists(sd_img, ec)) {
        sd_arg = " -drive file=\"" + sd_img.string() + "\",if=none,format=raw,cache=writethrough,id=sd"
                 " -device virtio-blk-device,drive=sd";
    }

    /* ARM virt enumerates virtio-blk in reverse order: put sd first, rfs second
     * so rfs = /dev/vda and sim_sd.img = /dev/vdb.
     * Enable multi-threaded TCG + 512MB TB cache + SMP 4 for higher throughput. */
    std::string cmd = "\"" + qemu + "\" -M virt -accel tcg,thread=multi,tb-size=512"
        " -smp 4 -cpu cortex-a15 -m 512M -nographic"
        " -kernel \"" + zimage + "\""
        + sd_arg +
        " -drive file=\"" + rootfs + "\",if=none,format=raw,cache=writethrough,id=rfs"
        " -device virtio-blk-device,drive=rfs"
        " -chardev socket,id=con,host=127.0.0.1,port=17504,nodelay=on -serial chardev:con"
        " -device virtio-serial-device"
        " -chardev socket,id=fb,host=127.0.0.1,port=17500,nodelay=on -device virtserialport,chardev=fb,name=sim.fb"
        " -chardev socket,id=ctrl,host=127.0.0.1,port=17501,nodelay=on -device virtserialport,chardev=ctrl,name=sim.ctrl"
        " -chardev socket,id=aud,host=127.0.0.1,port=17502,nodelay=on -device virtserialport,chardev=aud,name=sim.audio"
        " -chardev socket,id=imu,host=127.0.0.1,port=17503,nodelay=on -device virtserialport,chardev=imu,name=sim.imu"
        " -chardev socket,id=vid,host=127.0.0.1,port=17505,nodelay=on -device virtserialport,chardev=vid,name=sim.video"
        " -append \"console=ttyAMA0 root=/dev/vda rw rootwait\""
        " -no-reboot";

    STARTUPINFOA si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    std::vector<char> cmd_mut(cmd.begin(), cmd.end());
    cmd_mut.push_back('\0');
    std::string qemu_dir = std::filesystem::path(qemu).parent_path().string();
    if (!CreateProcessA(nullptr, cmd_mut.data(), nullptr, nullptr, FALSE,
                        CREATE_NO_WINDOW, nullptr,
                        qemu_dir.empty() ? nullptr : qemu_dir.c_str(), &si, &pi)) {
        std::snprintf(st.status_msg, sizeof(st.status_msg),
                      "Failed to launch QEMU (err %lu)", GetLastError());
        return false;
    }
    CloseHandle(pi.hThread);
    st.qemu_proc = pi.hProcess;
    std::snprintf(st.status_msg, sizeof(st.status_msg),
                  sd_arg.empty() ? "QEMU booting (no sim_sd.img)" : "QEMU booting (SD image + serial ready)");
    return true;
}
#endif

void build_test_pattern(std::vector<uint8_t> &rgba)
{
    rgba.resize(EPAS_DISP_W * EPAS_DISP_H * 4);
    for (int y = 0; y < EPAS_DISP_H; ++y) {
        for (int x = 0; x < EPAS_DISP_W; ++x) {
            size_t idx = static_cast<size_t>(y * EPAS_DISP_W + x) * 4;
            bool border = (x < 2 || x >= EPAS_DISP_W - 2 || y < 2 || y >= EPAS_DISP_H - 2);
            bool grid = (x % 40 == 0 || y % 40 == 0);
            uint8_t r = 18, g = 24, b = 33;
            if (y < 44) { r = 16; g = 20; b = 26; }
            else if (grid) { r = 28; g = 38; b = 52; }
            if (y >= 260 && y < 380 && x >= 38 && x < 322) {
                r = 32; g = 50; b = 74;
                if (x < 40 || x >= 320 || y < 262 || y >= 378) {
                    r = 120; g = 184; b = 248;
                }
            }
            if (border) { r = 84; g = 148; b = 224; }
            rgba[idx + 0] = r;
            rgba[idx + 1] = g;
            rgba[idx + 2] = b;
            rgba[idx + 3] = 255;
        }
    }
}

void write_ppm(const std::string &path, int w, int h, const std::vector<uint8_t> &rgb_flip)
{
    FILE *f = std::fopen(path.c_str(), "wb");
    if (!f) {
        std::fprintf(stderr, "write_ppm: failed to open %s\n", path.c_str());
        return;
    }
    std::fprintf(f, "P6\n%d %d\n255\n", w, h);
    for (int y = h - 1; y >= 0; --y) {
        const uint8_t *row = rgb_flip.data() + static_cast<size_t>(y * w * 3);
        std::fwrite(row, 1, static_cast<size_t>(w * 3), f);
    }
    std::fflush(f);
    std::fclose(f);
}

void parse_args(int argc, char **argv, AppState &st)
{
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--sd-root" && i + 1 < argc) {
            st.sd_root = argv[++i];
        } else if (a == "--screenshot" && i + 1 < argc) {
            st.screenshot_path = argv[++i];
            st.screenshot_frames = 5;
        } else if (a == "--cad") {
            st.use_cad_mesh = true;
        } else if (a == "--no-cad") {
            st.use_cad_mesh = false;
        } else if (a == "--no-qemu") {
            st.auto_qemu = false;
        } else if (a == "--wait-qemu") {
            st.wait_qemu_shot = true;
        } else if (a == "--serial") {
            st.show_serial = true;
        } else if (a == "--preset" && i + 1 < argc) {
            st.init_preset = std::atoi(argv[++i]);
        }
    }
    std::error_code ec;
#ifdef _WIN32
    std::filesystem::path exe_dir = get_exe_dir();
    if (std::filesystem::exists(exe_dir / "assets", ec))
        st.assets_dir = (exe_dir / "assets").string();
    if (st.sd_root.empty() && std::filesystem::exists(exe_dir / "sd", ec))
        st.sd_root = (exe_dir / "sd").string();
#endif
    if (st.sd_root.empty())
        st.sd_root = std::filesystem::current_path(ec).string();
}

void emit_key_event(AppState &st, int idx, bool down, uint32_t now_ms)
{
    static const uint16_t kEvCodes[5] = {
        EPAS_EV_KEY_1, EPAS_EV_KEY_2, EPAS_EV_KEY_3, EPAS_EV_KEY_4, EPAS_EV_KEY_0
    };
    if (idx < 0 || idx >= 5) return;
    if (st.key_down[idx] == down) return;
    st.key_down[idx] = down;
    st.net.send_key(kEvCodes[idx], down);

    if (idx == 4) {
        if (down) {
            st.key_down_ms[4] = now_ms;
            st.pwr_long_fired = false;
        } else {
            uint32_t held = now_ms - st.key_down_ms[4];
            if (!st.pwr_long_fired && held < 600u) {
                st.screen_on = !st.screen_on;
                std::snprintf(st.status_msg, sizeof(st.status_msg),
                              "PWR short press (%u ms): screen %s",
                              held, st.screen_on ? "ON" : "OFF");
            }
            st.pwr_long_fired = false;
        }
    }
}

void set_mouse_imu_lock(AppState &st, bool lock, const char *reason = nullptr)
{
    if (st.mouse_imu_locked == lock) return;
    st.mouse_imu_locked = lock;
    st.mouse_moved_this_frame = false;
    if (lock) {
        st.dragging_rot = false;
        st.dragging_pan = false;
        st.mouse_imu.reset();
        st.mouse_imu.set_base(glm::quat{1.0f, 0.0f, 0.0f, 0.0f});
        st.imu.rotation = st.mouse_imu.current_pose();
        st.mouse_lock_skip_first = true;
        st.last_imu_tx_tp = std::chrono::steady_clock::now();
        SDL_SetRelativeMouseMode(SDL_TRUE);
        st.net.send_imu(st.imu.sample_delta_packet(10000u));
        std::snprintf(st.status_msg, sizeof(st.status_msg),
                      "Mouse->IMU locked (FPS mode). Click / Esc to unlock, R to zero.");
    } else {
        SDL_SetRelativeMouseMode(SDL_FALSE);
        if (st.win) {
            int cx = static_cast<int>(st.last_disp_pos.x + st.last_disp_size.x * 0.5f);
            int cy = static_cast<int>(st.last_disp_pos.y + st.last_disp_size.y * 0.5f);
            SDL_WarpMouseInWindow(st.win, cx, cy);
        }
        st.mouse_imu.reset();
        st.imu.rotation = glm::quat{1.0f, 0.0f, 0.0f, 0.0f};
        /* Preserve tx_rotation so next delta packet snaps Guest straight back to 0 deg */
        st.net.send_imu(st.imu.sample_delta_packet(10000u));
        std::snprintf(st.status_msg, sizeof(st.status_msg), "%s",
                      reason ? reason : "Mouse->IMU unlocked.");
    }
}

void draw_key_button(const char *id, const char *label, int key_idx, AppState &st,
                     const ImVec2 &size, bool is_pwr = false)
{
    ImVec4 base = is_pwr ? ImVec4{0.46f, 0.22f, 0.20f, 1.0f} : ImVec4{0.20f, 0.24f, 0.30f, 1.0f};
    ImVec4 hov  = is_pwr ? ImVec4{0.60f, 0.28f, 0.25f, 1.0f} : ImVec4{0.28f, 0.34f, 0.42f, 1.0f};
    ImVec4 act  = ImVec4{0.22f, 0.52f, 0.89f, 1.0f};
    if (st.key_down[key_idx]) base = act;

    ImGui::PushStyleColor(ImGuiCol_Button, base);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, st.key_down[key_idx] ? act : hov);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, act);
    ImGui::PushID(id);
    ImGui::Button(label, size);
    bool held = ImGui::IsItemActive() && !st.mouse_imu_locked;
    ImGui::PopID();
    ImGui::PopStyleColor(3);

    uint32_t now = SDL_GetTicks();
    if (held != st.btn_prev[key_idx]) {
        st.btn_prev[key_idx] = held;
        emit_key_event(st, key_idx, held || st.kbd_down[key_idx], now);
    }
}

void draw_serial_window(AppState &st)
{
    if (!st.show_serial) return;
    ImGui::SetNextWindowSize(ImVec2{760, 420}, ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Serial Console (ttyAMA0)", &st.show_serial)) {
        ImGui::End();
        return;
    }

    ImGui::TextColored(st.serial.connected() ? ImVec4{0.35f, 0.90f, 0.45f, 1.0f}
                                             : ImVec4{0.90f, 0.70f, 0.30f, 1.0f},
                       st.serial.connected() ? "CONNECTED" : "WAITING");
    ImGui::SameLine();
    if (ImGui::SmallButton("ls /sd")) st.serial.send_line("ls -la /sd");
    ImGui::SameLine();
    if (ImGui::SmallButton("Battery"))
        st.serial.send_line("cat /sys/class/power_supply/*/capacity /sys/class/power_supply/*/status");
    ImGui::SameLine();
    if (ImGui::SmallButton("Audio")) st.serial.send_line("cat /proc/asound/cards /proc/asound/pcm");
    ImGui::SameLine();
    if (ImGui::SmallButton("Input")) st.serial.send_line("cat /sys/class/input/input*/name");
    ImGui::SameLine();
    if (ImGui::SmallButton("dmesg")) st.serial.send_line("dmesg | tail -n 25");
    ImGui::SameLine();
    if (ImGui::SmallButton("Ctrl+C")) st.serial.send_ctrl_c();
    ImGui::SameLine();
    if (ImGui::SmallButton("Clear")) st.serial.clear();
    ImGui::SameLine();
    ImGui::Checkbox("Auto-scroll", &st.serial_autoscroll);
    ImGui::Separator();

    if (st.serial.take_dirty())
        st.serial_cached = st.serial.snapshot_text();

    float footer_h = ImGui::GetFrameHeightWithSpacing() + 6.0f;
    ImGui::BeginChild("SerialLog", ImVec2{0, -footer_h}, true, ImGuiWindowFlags_HorizontalScrollbar);
    ImGui::TextUnformatted(st.serial_cached.c_str());
    if (st.serial_autoscroll && ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 20.0f)
        ImGui::SetScrollHereY(1.0f);
    ImGui::EndChild();

    if (st.serial_focus_input) {
        ImGui::SetKeyboardFocusHere();
        st.serial_focus_input = false;
    }
    ImGui::SetNextItemWidth(-70.0f);
    bool submit = ImGui::InputText("##serial_in", st.serial_cmd, sizeof(st.serial_cmd),
                                   ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SameLine();
    submit |= ImGui::Button("Send", ImVec2{60.0f, 0.0f});
    if (submit) {
        st.serial.send_line(st.serial_cmd);
        st.serial_cmd[0] = '\0';
        st.serial_focus_input = true;
    }
    ImGui::End();
}

} // namespace

int main(int argc, char **argv)
{
    AppState st;
    parse_args(argc, argv, st);
    build_test_pattern(st.fb_rgba);

    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_TIMER) != 0) {
        std::fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }

    SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, 0);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);

    SDL_Window *win = SDL_CreateWindow(
        "ArkEPass Passport Simulator (QEMU Edition)",
        SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
        1220, 860,
        SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
    if (!win) {
        std::fprintf(stderr, "SDL_CreateWindow failed: %s\n", SDL_GetError());
        SDL_Quit();
        return 1;
    }
    st.win = win;

    SDL_GLContext gl_ctx = SDL_GL_CreateContext(win);
    if (!gl_ctx || !gl_mini_load(SDL_GL_GetProcAddress)) {
        std::fprintf(stderr, "OpenGL 3.3 init failed\n");
        SDL_DestroyWindow(win);
        SDL_Quit();
        return 1;
    }
    SDL_GL_MakeCurrent(win, gl_ctx);
    SDL_GL_SetSwapInterval(1);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO &imgui_io = ImGui::GetIO();
    {
        const char *font_candidates[] = {
            "C:\\Windows\\Fonts\\msyh.ttc",
            "C:\\Windows\\Fonts\\msyh.ttf",
            "C:\\Windows\\Fonts\\simhei.ttf",
        };
        std::error_code fec;
        for (const char *fc : font_candidates) {
            if (std::filesystem::exists(fc, fec)) {
                imgui_io.Fonts->AddFontFromFileTTF(
                    fc, 15.0f, nullptr, imgui_io.Fonts->GetGlyphRangesChineseFull());
                break;
            }
        }
    }
    ImGui::StyleColorsDark();
    ImGuiStyle &style = ImGui::GetStyle();
    style.WindowRounding = 6.0f;
    style.FrameRounding = 5.0f;
    style.Colors[ImGuiCol_WindowBg] = ImVec4{0.09f, 0.11f, 0.14f, 1.0f};
    ImGui_ImplSDL2_InitForOpenGL(win, gl_ctx);
    ImGui_ImplOpenGL3_Init("#version 330");

    GLuint disp_tex = 0;
    pglGenTextures(1, &disp_tex);
    pglBindTexture(GL_TEXTURE_2D, disp_tex);
    pglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    pglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    pglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    pglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    pglTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, EPAS_DISP_W, EPAS_DISP_H, 0,
                  GL_RGBA, GL_UNSIGNED_BYTE, st.fb_rgba.data());

    st.vp3d.init(st.assets_dir);
    st.use_cad_mesh = st.use_cad_mesh && st.vp3d.has_cad_mesh();
    if (st.init_preset >= 0 && st.init_preset < 8)
        st.imu.set_preset(st.init_preset);
    st.audio.set_volume(st.audio_vol);
    st.audio.on_capture = [&](const int16_t *samples, size_t frames) {
        if (st.cap_active_guest)
            st.net.send_audio_capture(samples, frames, st.audio.capture_channels());
    };
    (void)st.audio.start_playback(st.audio.selected_playback_idx(), 48000u, 2u);
    (void)st.audio.start_capture(st.audio.selected_capture_idx(), 48000u, 2u);

    st.net.on_frame = [&](const sim_fb_hdr_t &hdr, const uint8_t *payload, size_t len) {
        if (hdr.w != EPAS_DISP_W || hdr.h != EPAS_DISP_H) return;
        std::lock_guard<std::mutex> lock(st.fb_mu);
        st.screen_on = (hdr.bl_power == 0);
        if (hdr.fmt == 0 && len >= EPAS_DISP_W * EPAS_DISP_H * 4u) {
            st.fb_rgba.resize(EPAS_DISP_W * EPAS_DISP_H * 4u);
            for (size_t i = 0; i < EPAS_DISP_W * EPAS_DISP_H; ++i) {
                st.fb_rgba[i * 4 + 0] = payload[i * 4 + 2];
                st.fb_rgba[i * 4 + 1] = payload[i * 4 + 1];
                st.fb_rgba[i * 4 + 2] = payload[i * 4 + 0];
                st.fb_rgba[i * 4 + 3] = 255; /* full DRM composited plane 0+1+2 */
            }
            st.fb_dirty = true;
            st.fb_full_dirty = true;
            st.fb_seq = hdr.seq;
        }
    };
    st.net.on_frame_rect = [&](const sim_fb_rect_hdr_t &hdr, const uint8_t *payload, size_t len) {
        if (hdr.w == 0 || hdr.h == 0 || hdr.x + hdr.w > EPAS_DISP_W || hdr.y + hdr.h > EPAS_DISP_H)
            return;
        size_t need = static_cast<size_t>(hdr.w) * hdr.h * 4u;
        if (hdr.fmt != 0 || len < need) return;
        std::lock_guard<std::mutex> lock(st.fb_mu);
        st.screen_on = (hdr.bl_power == 0);
        if (st.fb_rgba.size() != EPAS_DISP_W * EPAS_DISP_H * 4u)
            st.fb_rgba.resize(EPAS_DISP_W * EPAS_DISP_H * 4u, 0);
        for (uint16_t y = 0; y < hdr.h; ++y) {
            const uint8_t *src = payload + static_cast<size_t>(y) * hdr.w * 4u;
            uint8_t *dst = st.fb_rgba.data() + static_cast<size_t>(hdr.y + y) * EPAS_DISP_W * 4u +
                           static_cast<size_t>(hdr.x) * 4u;
            for (uint16_t x = 0; x < hdr.w; ++x) {
                dst[x * 4 + 0] = src[x * 4 + 2];
                dst[x * 4 + 1] = src[x * 4 + 1];
                dst[x * 4 + 2] = src[x * 4 + 0];
                dst[x * 4 + 3] = 255;
            }
        }
        if (!st.fb_dirty) {
            st.dirty_x0 = hdr.x;
            st.dirty_y0 = hdr.y;
            st.dirty_x1 = hdr.x + hdr.w;
            st.dirty_y1 = hdr.y + hdr.h;
        } else if (!st.fb_full_dirty) {
            st.dirty_x0 = std::min(st.dirty_x0, static_cast<int>(hdr.x));
            st.dirty_y0 = std::min(st.dirty_y0, static_cast<int>(hdr.y));
            st.dirty_x1 = std::max(st.dirty_x1, static_cast<int>(hdr.x + hdr.w));
            st.dirty_y1 = std::max(st.dirty_y1, static_cast<int>(hdr.y + hdr.h));
        }
        st.fb_dirty = true;
        st.fb_seq = hdr.seq;
    };
    st.net.on_audio_fmt = [&](uint32_t rate, uint16_t ch, uint16_t bits) {
        if (!st.audio.start_playback(st.audio.selected_playback_idx(), rate, ch, bits)) {
            std::string err = st.audio.last_error();
            std::snprintf(st.status_msg, sizeof(st.status_msg),
                          "Audio err: %s", err.empty() ? "open failed" : err.c_str());
        }
    };
    st.net.on_audio = [&](const uint8_t *data, size_t bytes, uint16_t ch, uint16_t bits) {
        st.audio_pkts.fetch_add(1u, std::memory_order_relaxed);
        st.audio.push_pcm_bytes(data, bytes, ch, bits);
    };
    st.net.on_audio_cap_ctl = [&](const sim_audio_cap_ctl_t &ctl) {
        st.cap_active_guest = (ctl.active != 0);
        if (ctl.active) {
            (void)st.audio.start_capture(st.audio.selected_capture_idx(),
                                         ctl.sample_rate ? ctl.sample_rate : 48000u,
                                         ctl.channels ? ctl.channels : 2u,
                                         ctl.bits ? ctl.bits : 16u);
        }
    };
    st.net.on_audio_vol = [&](uint32_t vol_pct) {
        st.audio_vol = std::clamp(static_cast<float>(vol_pct) / 100.0f, 0.0f, 1.0f);
        st.audio.set_volume(st.audio_vol);
    };
    st.vdec.on_frame = [&](uint32_t sid, uint32_t slot, uint32_t w, uint32_t h,
                           uint32_t bpl, const uint8_t *nv12, size_t nv12_len) {
        st.net.send_vdec_frame(sid, slot, w, h, bpl, nv12, nv12_len);
        st.vdec_frames.fetch_add(1u, std::memory_order_relaxed);
    };
    st.vdec.on_done = [&](uint32_t sid, uint32_t seq, uint32_t status) {
        st.net.send_vdec_done(sid, seq, status);
    };
    st.vdec.start();
    st.net.on_vdec_reset = [&](uint32_t session_id) {
        st.vdec.reset(session_id);
    };
    st.net.on_vdec_req = [&](const sim_vdec_req_hdr_t &hdr,
                             const uint8_t *ctrl, size_t ctrl_len,
                             const uint8_t *nal, size_t nal_len) {
        st.vdec.enqueue(hdr, ctrl, ctrl_len, nal, nal_len);
    };

    (void)st.net.start();
    (void)st.serial.start();
#ifdef _WIN32
    if (st.auto_qemu && (st.screenshot_path.empty() || st.wait_qemu_shot))
        (void)start_qemu(st);
#endif

    bool running = true;
    uint32_t last_ticks = SDL_GetTicks();
    uint32_t last_imu_tx = last_ticks;
    st.last_imu_tx_tp = std::chrono::steady_clock::now();
    int frame_no = 0;

    auto send_imu_now = [&]() {
        auto tp = std::chrono::steady_clock::now();
        uint32_t dt_us = static_cast<uint32_t>(std::clamp<long long>(
            std::chrono::duration_cast<std::chrono::microseconds>(tp - st.last_imu_tx_tp).count(),
            1000LL, 100000LL));
        st.last_imu_tx_tp = tp;
        last_imu_tx = SDL_GetTicks();
        st.net.send_imu(st.imu.sample_delta_packet(dt_us));
    };

    while (running) {
        st.mouse_moved_this_frame = false;
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            /* While FPS mouse->IMU lock is active, intercept clicks & relative motion
             * so clicking unlocks cleanly without hitting stray ImGui buttons. */
            if (st.mouse_imu_locked) {
                if (ev.type == SDL_MOUSEMOTION) {
                    if (st.mouse_lock_skip_first) {
                        st.mouse_lock_skip_first = false;
                    } else {
                        auto ev_tp = std::chrono::steady_clock::now();
                        float dt_ev = std::clamp(
                            std::chrono::duration<float>(ev_tp - st.last_imu_tx_tp).count(),
                            0.001f, 0.1f);
                        st.mouse_imu.apply_relative_pixels(
                            static_cast<float>(ev.motion.xrel),
                            static_cast<float>(ev.motion.yrel),
                            st.last_disp_size.x * 0.5f,
                            st.last_disp_size.y * 0.5f);
                        st.imu.rotation = st.mouse_imu.current_pose();
                        st.imu.step(dt_ev, true);
                        /* Angle-conserving zero-delay IMU packet directly on motion */
                        send_imu_now();
                        st.mouse_moved_this_frame = true;
                    }
                    continue;
                }
                if (ev.type == SDL_MOUSEBUTTONDOWN &&
                    (ev.button.button == SDL_BUTTON_LEFT || ev.button.button == SDL_BUTTON_RIGHT)) {
                    set_mouse_imu_lock(st, false, "Mouse->IMU unlocked (click).");
                    continue;
                }
                if (ev.type == SDL_MOUSEBUTTONUP || ev.type == SDL_MOUSEWHEEL)
                    continue;
                if (ev.type == SDL_WINDOWEVENT && ev.window.event == SDL_WINDOWEVENT_FOCUS_LOST) {
                    set_mouse_imu_lock(st, false, "Mouse->IMU unlocked (window lost focus).");
                }
            }

            ImGui_ImplSDL2_ProcessEvent(&ev);
            if (ev.type == SDL_QUIT) running = false;

            /* Only block device keys when typing in a text box (e.g. Serial input),
             * NOT while dragging the 3D board (fixes WantCaptureKeyboard swallowing 1/2/3/4). */
            bool typing = ImGui::GetIO().WantTextInput;
            if ((ev.type == SDL_KEYDOWN || ev.type == SDL_KEYUP) && !ev.key.repeat) {
                bool down = (ev.type == SDL_KEYDOWN);
                uint32_t now = SDL_GetTicks();
                if (down && typing) continue;
                int kidx = -1;
                switch (ev.key.keysym.sym) {
                case SDLK_1:
                case SDLK_UP: kidx = 0; break;
                case SDLK_2:
                case SDLK_DOWN: kidx = 1; break;
                case SDLK_3:
                case SDLK_RETURN:
                case SDLK_KP_ENTER: kidx = 2; break;
                case SDLK_4:
                case SDLK_BACKSPACE: kidx = 3; break;
                case SDLK_5:
                case SDLK_p: kidx = 4; break;
                case SDLK_r:
                    if (down) {
                        st.mouse_imu.reset();
                        st.imu.rotation = glm::quat{1.0f, 0.0f, 0.0f, 0.0f};
                        send_imu_now();
                    }
                    break;
                case SDLK_F5:
                    if (down) st.net.send_cmd(SIM_CMD_SYNC_SD);
                    break;
                case SDLK_ESCAPE:
                    if (down) {
                        if (st.mouse_imu_locked)
                            set_mouse_imu_lock(st, false, "Mouse->IMU unlocked (Esc).");
                        else if (st.screenshot_path.empty())
                            running = false;
                    }
                    break;
                default: break;
                }
                if (kidx >= 0) {
                    st.kbd_down[kidx] = down;
                    emit_key_event(st, kidx, down || st.btn_prev[kidx], now);
                }
            }
        }

        uint32_t now = SDL_GetTicks();
        float dt = static_cast<float>(now - last_ticks) * 0.001f;
        last_ticks = now;

        if (st.key_down[4] && !st.pwr_long_fired && (now - st.key_down_ms[4]) >= 600u) {
            st.pwr_long_fired = true;
            std::snprintf(st.status_msg, sizeof(st.status_msg),
                          "PWR long press (600 ms): LV_KEY_END -> shutdown confirm");
        }

        if (st.mouse_imu_locked) {
            st.mouse_imu.step(dt, st.mouse_moved_this_frame);
            st.imu.rotation = st.mouse_imu.current_pose();
            st.imu.step(dt, true); /* keep exact mouse-controlled pose (no spring fight) */
        } else {
            st.imu.step(dt, st.dragging_rot);
        }
        if (now - last_imu_tx >= 10u)
            send_imu_now();

        {
            std::lock_guard<std::mutex> lock(st.fb_mu);
            if (st.fb_dirty && st.fb_rgba.size() == EPAS_DISP_W * EPAS_DISP_H * 4u) {
                pglBindTexture(GL_TEXTURE_2D, disp_tex);
                if (st.fb_full_dirty) {
                    pglTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, EPAS_DISP_W, EPAS_DISP_H,
                                     GL_RGBA, GL_UNSIGNED_BYTE, st.fb_rgba.data());
                } else {
                    int rx = st.dirty_x0;
                    int ry = st.dirty_y0;
                    int rw = st.dirty_x1 - st.dirty_x0;
                    int rh = st.dirty_y1 - st.dirty_y0;
                    if (rw > 0 && rh > 0) {
                        size_t rstride = static_cast<size_t>(rw) * 4u;
                        st.fb_rect_stage.resize(rstride * static_cast<size_t>(rh));
                        for (int y = 0; y < rh; ++y) {
                            std::memcpy(st.fb_rect_stage.data() + static_cast<size_t>(y) * rstride,
                                        st.fb_rgba.data() + static_cast<size_t>(ry + y) * EPAS_DISP_W * 4u +
                                            static_cast<size_t>(rx) * 4u,
                                        rstride);
                        }
                        pglTexSubImage2D(GL_TEXTURE_2D, 0, rx, ry, rw, rh,
                                         GL_RGBA, GL_UNSIGNED_BYTE, st.fb_rect_stage.data());
                    }
                }
                st.fb_dirty = false;
                st.fb_full_dirty = false;
            }
        }

        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplSDL2_NewFrame();
        ImGui::NewFrame();

        int win_w = 0, win_h = 0;
        SDL_GetWindowSize(win, &win_w, &win_h);
        ImGui::SetNextWindowPos(ImVec2{0, 0});
        ImGui::SetNextWindowSize(ImVec2{static_cast<float>(win_w), static_cast<float>(win_h)});
        ImGui::Begin("Main", nullptr,
                     ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                     ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
                     ImGuiWindowFlags_NoBringToFrontOnFocus);

        /* Top Toolbar: System & Audio I/O ONLY (no IMU actions here) */
        ImGui::BeginChild("TopBar", ImVec2{0.0f, 38.0f}, true,
                          ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        {
            const auto &pb_devs = st.audio.playback_devices();
            int pb_cur = st.audio.selected_playback_idx();
            const char *pb_lbl = (pb_cur >= 0 && static_cast<size_t>(pb_cur) < pb_devs.size())
                                 ? pb_devs[pb_cur].name.c_str() : "Default";
            ImGui::Text("Out:"); ImGui::SameLine();
            ImGui::SetNextItemWidth(190.0f);
            if (ImGui::BeginCombo("##out_dev", pb_lbl)) {
                for (int i = 0; i < static_cast<int>(pb_devs.size()); ++i) {
                    bool sel = (i == pb_cur);
                    if (ImGui::Selectable(pb_devs[i].name.c_str(), sel))
                        (void)st.audio.start_playback(i, st.audio.sample_rate(),
                                                      st.audio.sample_channels(),
                                                      st.audio.sample_bits(), true);
                    if (sel) ImGui::SetItemDefaultFocus();
                }
                ImGui::EndCombo();
            }
            ImGui::SameLine();
            bool om = st.audio.output_mute();
            if (ImGui::Button(om ? "M##om" : "S##om", ImVec2{26.0f, 0.0f}))
                st.audio.set_output_mute(!om);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(86.0f);
            float vol_pct = st.audio_vol * 100.0f;
            if (ImGui::SliderFloat("##vol", &vol_pct, 0.0f, 100.0f, "%.0f%%")) {
                st.audio_vol = vol_pct * 0.01f;
                st.audio.set_volume(st.audio_vol);
            }

            ImGui::SameLine(); ImGui::TextDisabled("|"); ImGui::SameLine();

            const auto &cap_devs = st.audio.capture_devices();
            int cap_cur = st.audio.selected_capture_idx();
            const char *cap_lbl = (cap_cur >= 0 && static_cast<size_t>(cap_cur) < cap_devs.size())
                                  ? cap_devs[cap_cur].name.c_str() : "Default Mic";
            ImGui::Text("In:"); ImGui::SameLine();
            ImGui::SetNextItemWidth(180.0f);
            if (ImGui::BeginCombo("##in_dev", cap_lbl)) {
                for (int i = 0; i < static_cast<int>(cap_devs.size()); ++i) {
                    bool sel = (i == cap_cur);
                    if (ImGui::Selectable(cap_devs[i].name.c_str(), sel))
                        (void)st.audio.start_capture(i, st.audio.capture_sample_rate(),
                                                     st.audio.capture_channels(), 16u, true);
                    if (sel) ImGui::SetItemDefaultFocus();
                }
                ImGui::EndCombo();
            }
            ImGui::SameLine();
            bool cm = st.audio.capture_mute();
            if (ImGui::Button(cm ? "X##cm" : "Mic##cm"))
                st.audio.set_capture_mute(!cm);
            ImGui::SameLine();
            ImGui::ProgressBar(st.audio.mic_level(), ImVec2{64.0f, 0.0f}, "");

            ImGui::SameLine(); ImGui::TextDisabled("|"); ImGui::SameLine();
            if (st.serial.connected())
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4{0.18f, 0.50f, 0.28f, 1.0f});
            if (ImGui::Button(st.show_serial ? "Serial*" : "Serial")) {
                st.show_serial = !st.show_serial;
                if (st.show_serial) st.serial_focus_input = true;
            }
            if (st.serial.connected())
                ImGui::PopStyleColor();
#ifdef _WIN32
            ImGui::SameLine();
            if (ImGui::Button(st.qemu_proc ? "Reboot" : "Boot"))
                (void)start_qemu(st);
#endif
        }
        ImGui::EndChild();

        /* Left Pane: Pure Device Hardware (Keys + 100% unoccluded 360x640 display) */
        ImGui::BeginChild("LeftPane", ImVec2{520.0f, 0.0f}, true,
                          ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        ImGui::Text("Device (360x640)  |  QEMU: %s",
                    st.net.any_connected() ? "RUNNING" : (st.qemu_proc ? "BOOTING..." : "OFFLINE"));
        ImGui::Separator();

        const float keys_x = 12.0f;
        const float screen_x = 132.0f;
        const float screen_y = 54.0f;

        auto place_btn = [&](float y_off, const char *id, const char *lbl, int idx, bool is_pwr) {
            ImGui::SetCursorPos(ImVec2{keys_x, screen_y + y_off});
            draw_key_button(id, lbl, idx, st, ImVec2{108.0f, 32.0f}, is_pwr);
        };
        place_btn(-20.0f, "k1", "1  KEY_1 UP", 0, false);
        place_btn( 26.0f, "k2", "2  KEY_2 DN", 1, false);
        place_btn(111.0f, "k3", "3  KEY_3 OK", 2, false);
        place_btn(204.0f, "k4", "4  KEY_4 BK", 3, false);

        /* FEL intentionally disabled (not emulated) */
        ImGui::SetCursorPos(ImVec2{keys_x, screen_y + 297.0f});
        ImGui::BeginDisabled(true);
        ImGui::Button("FEL (N/A)", ImVec2{108.0f, 28.0f});
        ImGui::EndDisabled();

        ImGui::SetCursorPos(ImVec2{keys_x, screen_y + 436.0f});
        ImGui::TextDisabled("TF-Card Slot");
        place_btn(568.0f, "k5", "5  PWR", 4, true);

        ImGui::SetCursorPos(ImVec2{screen_x, screen_y});
        ImVec2 disp_pos = ImGui::GetCursorScreenPos();
        ImVec2 disp_end{disp_pos.x + EPAS_DISP_W, disp_pos.y + EPAS_DISP_H};
        st.last_disp_pos = disp_pos;
        st.last_disp_size = ImVec2{static_cast<float>(EPAS_DISP_W), static_cast<float>(EPAS_DISP_H)};
        ImDrawList *dl = ImGui::GetWindowDrawList();

        /* Draw pure device framebuffer with ZERO occlusion inside [disp_pos, disp_end]. */
        dl->AddImage(static_cast<ImTextureID>(static_cast<uintptr_t>(disp_tex)),
                     disp_pos, disp_end);
        ImGui::InvisibleButton("##screen_imu_pad",
                               ImVec2{static_cast<float>(EPAS_DISP_W), static_cast<float>(EPAS_DISP_H)});
        bool screen_hovered = ImGui::IsItemHovered();
        if (!st.mouse_imu_locked && screen_hovered && ImGui::IsItemClicked(ImGuiMouseButton_Left))
            set_mouse_imu_lock(st, true);
        if (screen_hovered && !st.mouse_imu_locked)
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);

        /* State indicator ring strictly OUTSIDE the 360x640 screen bounds */
        if (st.mouse_imu_locked) {
            dl->AddRect(ImVec2{disp_pos.x - 3.0f, disp_pos.y - 3.0f},
                        ImVec2{disp_end.x + 3.0f, disp_end.y + 3.0f},
                        IM_COL32(88, 180, 255, 255), 2.0f, 0, 2.0f);
        } else if (screen_hovered) {
            dl->AddRect(ImVec2{disp_pos.x - 2.0f, disp_pos.y - 2.0f},
                        ImVec2{disp_end.x + 2.0f, disp_end.y + 2.0f},
                        IM_COL32(120, 184, 248, 175), 2.0f, 0, 1.5f);
        }

        if (!st.screen_on) {
            dl->AddRectFilled(disp_pos, disp_end, IM_COL32(0, 0, 0, 225));
        } else if (!st.net.fb_connected()) {
            dl->AddText(ImVec2{disp_pos.x + 104, disp_pos.y + 288},
                        IM_COL32(215, 232, 250, 255), "ArkEPass Simulator");
            dl->AddText(ImVec2{disp_pos.x + 88, disp_pos.y + 318},
                        IM_COL32(150, 175, 205, 255), "Booting QEMU display...");
            dl->AddText(ImVec2{disp_pos.x + 82, disp_pos.y + 344},
                        IM_COL32(125, 145, 170, 255), "Keys: 1/2/3/4/5 or arrows");
        }

        /* Dedicated footer outside the screen for all device status & mouse hint */
        ImGui::SetCursorPos(ImVec2{12.0f, screen_y + EPAS_DISP_H + 10.0f});
        if (st.mouse_imu_locked) {
            ImGui::TextColored(ImVec4{0.35f, 0.72f, 1.0f, 1.0f},
                               "[锁定] 鼠标控姿中（单击 / Esc 解锁 · R 归零）");
        } else {
            ImGui::TextDisabled("[提示] 点击上方画面进入 FPS 鼠标控姿（指针自动隐藏不遮挡）");
        }
        ImGui::Text("VDEC: %u (drop %llu)  |  AUD: %uHz %ubit  |  WASAPI %s (drop %llu)",
                    st.vdec_frames.load(),
                    static_cast<unsigned long long>(st.vdec.dropped_unmapped()),
                    st.audio.sample_rate(), st.audio.sample_bits(),
                    st.audio.running() ? "ON" : "OFF",
                    static_cast<unsigned long long>(st.audio.frames_dropped()));
        ImGui::TextDisabled("SD: %s", st.sd_root.c_str());
        ImGui::TextDisabled("%s", st.status_msg);
        ImGui::EndChild();

        ImGui::SameLine();

        /* Right Pane: 3 Cleanly Separated Functional Cards */
        ImGui::BeginChild("RightPane", ImVec2{0.0f, 0.0f}, false);
        const float card_mouse_h = 166.0f;
        const float card_telem_h = 104.0f;
        const float card_3d_h = std::max(300.0f, ImGui::GetContentRegionAvail().y - card_mouse_h - card_telem_h - 16.0f);

        /* Card 1: 3D Attitude Preview */
        ImGui::BeginChild("Card3D", ImVec2{0.0f, card_3d_h}, true);
        {
            ImGui::Text("3D Attitude%s", st.vp3d.has_cad_texture() ? "  [Silkscreen]" : "");
            ImGui::SameLine();
            if (st.mouse_imu_locked)
                ImGui::TextColored(ImVec4{0.35f, 0.72f, 1.0f, 1.0f}, "[鼠标控姿]");
            else
                ImGui::TextDisabled("[3D拖动]");
            ImGui::SameLine(std::max(220.0f, ImGui::GetWindowContentRegionMax().x - 182.0f));
            if (ImGui::SmallButton("Recenter (R)")) {
                st.mouse_imu.reset();
                st.imu.rotation = glm::quat{1.0f, 0.0f, 0.0f, 0.0f};
                send_imu_now();
            }
            ImGui::SameLine();
            if (ImGui::SmallButton("Reset Cam"))
                st.vp3d.reset_camera();

            ImVec2 avail = ImGui::GetContentRegionAvail();
            int vp_w = std::max(240, static_cast<int>(avail.x));
            int vp_h = std::max(180, static_cast<int>(avail.y - 76.0f));
            st.vp3d.resize(vp_w, vp_h);
            st.vp3d.render(st.imu.rotation, st.key_down, false,
                           st.show_board_axes, st.show_sensor_axes, st.use_cad_mesh);

            ImGui::Image(static_cast<ImTextureID>(static_cast<uintptr_t>(st.vp3d.color_texture())),
                         ImVec2{static_cast<float>(vp_w), static_cast<float>(vp_h)},
                         ImVec2{0, 1}, ImVec2{1, 0});
            bool hovered = ImGui::IsItemHovered();
            ImGuiIO &io = ImGui::GetIO();
            if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) st.dragging_rot = true;
            if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) st.dragging_pan = true;
            if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) st.dragging_rot = false;
            if (!ImGui::IsMouseDown(ImGuiMouseButton_Right)) st.dragging_pan = false;
            if (st.dragging_rot)
                st.imu.apply_arcball_drag(io.MouseDelta.x, io.MouseDelta.y,
                                          static_cast<float>(std::min(vp_w, vp_h)), true);
            if (st.dragging_pan) {
                st.vp3d.cam_pan.x -= io.MouseDelta.x * 0.25f;
                st.vp3d.cam_pan.y += io.MouseDelta.y * 0.25f;
            }
            if (hovered && std::fabs(io.MouseWheel) > 0.01f)
                st.vp3d.cam_distance = std::clamp(st.vp3d.cam_distance - io.MouseWheel * 12.0f, 95.0f, 360.0f);
            if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                st.mouse_imu.reset();
                st.imu.recenter();
            }

            static const char *kPresets[] = {"Flat", "Portrait", "Left 15", "Right 15", "Fwd 15", "Back 15", "Land L", "Back"};
            for (int i = 0; i < 8; ++i) {
                if (i > 0) ImGui::SameLine();
                if (ImGui::SmallButton(kPresets[i])) st.imu.set_preset(i);
            }
            ImGui::Checkbox("Spring-back", &st.imu.spring_back); ImGui::SameLine();
            ImGui::Checkbox("Noise", &st.imu.inject_noise); ImGui::SameLine();
            ImGui::Checkbox("Board Axes", &st.show_board_axes); ImGui::SameLine();
            ImGui::Checkbox("Sensor Axes", &st.show_sensor_axes);
            if (st.vp3d.has_cad_mesh()) {
                ImGui::SameLine();
                ImGui::Checkbox("CAD OBJ", &st.use_cad_mesh);
            }
        }
        ImGui::EndChild();

        /* Card 2: Mouse -> IMU Control (Visualizer Radar + Aligned Parameter Table) */
        ImGui::BeginChild("CardMouseImu", ImVec2{0.0f, card_mouse_h}, true);
        {
            MouseImuSolution sol = st.mouse_imu.current_solution();
            ImGui::Text("Mouse -> IMU (统一反解基准)");
            ImGui::SameLine();
            if (st.mouse_imu_locked)
                ImGui::TextColored(ImVec4{0.35f, 0.72f, 1.0f, 1.0f}, "[LOCKED]");
            else
                ImGui::TextDisabled("[IDLE]");
            ImGui::SameLine(std::max(260.0f, ImGui::GetWindowContentRegionMax().x - 190.0f));
            ImGui::TextDisabled("off(%+.2f,%+.2f) tilt(%+.1f°,%+.1f°)",
                                st.mouse_imu.offset.x, st.mouse_imu.offset.y,
                                sol.tilt_deg.x, sol.tilt_deg.y);
            ImGui::Separator();

            /* Left: 112x112 virtual stick radar (all pointer visualization lives here!) */
            const float pad_sz = 112.0f;
            ImVec2 rp = ImGui::GetCursorScreenPos();
            ImVec2 re{rp.x + pad_sz, rp.y + pad_sz};
            ImVec2 rc{rp.x + pad_sz * 0.5f, rp.y + pad_sz * 0.5f};
            ImDrawList *rdl = ImGui::GetWindowDrawList();
            rdl->AddRectFilled(rp, re, IM_COL32(16, 24, 36, 255), 8.0f);
            rdl->AddRect(rp, re,
                         st.mouse_imu_locked ? IM_COL32(88, 180, 255, 255) : IM_COL32(62, 82, 108, 255),
                         8.0f, 0, st.mouse_imu_locked ? 1.8f : 1.0f);
            rdl->AddLine(ImVec2{rp.x + 8.0f, rc.y}, ImVec2{re.x - 8.0f, rc.y}, IM_COL32(42, 60, 82, 255));
            rdl->AddLine(ImVec2{rc.x, rp.y + 8.0f}, ImVec2{rc.x, re.y - 8.0f}, IM_COL32(42, 60, 82, 255));
            /* Deadzone square */
            float dz_px = std::clamp(st.mouse_imu.params.deadzone_norm, 0.0f, 0.5f) * (pad_sz * 0.44f);
            if (dz_px >= 2.0f) {
                rdl->AddRect(ImVec2{rc.x - dz_px, rc.y - dz_px}, ImVec2{rc.x + dz_px, rc.y + dz_px},
                             IM_COL32(95, 118, 145, 180), 2.0f);
            }
            /* Offset vector + reticle dot */
            ImVec2 dot{
                rc.x + st.mouse_imu.offset.x * (pad_sz * 0.42f),
                rc.y + st.mouse_imu.offset.y * (pad_sz * 0.42f)
            };
            rdl->AddCircleFilled(rc, 2.5f, IM_COL32(160, 185, 210, 200));
            rdl->AddLine(rc, dot, st.mouse_imu_locked ? IM_COL32(88, 180, 255, 230) : IM_COL32(120, 140, 165, 180), 1.8f);
            rdl->AddCircle(dot, 7.0f, st.mouse_imu_locked ? IM_COL32(88, 180, 255, 255) : IM_COL32(140, 160, 185, 220), 16, 1.5f);
            rdl->AddCircleFilled(dot, 3.0f, st.mouse_imu_locked ? IM_COL32(244, 185, 66, 255) : IM_COL32(190, 205, 225, 220));
            ImGui::Dummy(ImVec2{pad_sz, pad_sz});

            ImGui::SameLine(0.0f, 14.0f);

            /* Right: Aligned 2-column parameter grid */
            ImGui::BeginGroup();
            if (ImGui::BeginTable("MouseImuTbl", 4, ImGuiTableFlags_SizingStretchSame)) {
                ImGui::TableSetupColumn("L1", ImGuiTableColumnFlags_WidthFixed, 68.0f);
                ImGui::TableSetupColumn("V1", ImGuiTableColumnFlags_WidthStretch);
                ImGui::TableSetupColumn("L2", ImGuiTableColumnFlags_WidthFixed, 68.0f);
                ImGui::TableSetupColumn("V2", ImGuiTableColumnFlags_WidthStretch);

                ImGui::TableNextRow();
                ImGui::TableNextColumn(); ImGui::TextUnformatted("Sens");
                ImGui::TableNextColumn(); ImGui::SetNextItemWidth(-1.0f);
                ImGui::SliderFloat("##mi_sens", &st.mouse_imu.params.sensitivity, 0.2f, 4.0f, "%.2f");
                ImGui::TableNextColumn(); ImGui::TextUnformatted("Max Tilt");
                ImGui::TableNextColumn(); ImGui::SetNextItemWidth(-1.0f);
                ImGui::SliderFloat("##mi_max", &st.mouse_imu.params.max_tilt_deg, 5.0f, 45.0f, "%.0f°");

                ImGui::TableNextRow();
                ImGui::TableNextColumn(); ImGui::TextUnformatted("Deadzone");
                ImGui::TableNextColumn(); ImGui::SetNextItemWidth(-1.0f);
                ImGui::SliderFloat("##mi_dz", &st.mouse_imu.params.deadzone_norm, 0.0f, 0.25f, "%.2f");
                ImGui::TableNextColumn(); ImGui::TextUnformatted("FW DZ");
                ImGui::TableNextColumn(); ImGui::SetNextItemWidth(-1.0f);
                ImGui::SliderFloat("##mi_fwdz", &st.mouse_imu.params.fw_deadzone_deg, 0.0f, 5.0f, "%.1f°");

                ImGui::EndTable();
            }
            ImGui::Spacing();
            ImGui::Checkbox("Inv X##mi", &st.mouse_imu.params.invert_x); ImGui::SameLine(0.0f, 14.0f);
            ImGui::Checkbox("Inv Y##mi", &st.mouse_imu.params.invert_y); ImGui::SameLine(0.0f, 14.0f);
            ImGui::Checkbox("Spring Ctr##mi", &st.mouse_imu.params.spring_center);
            ImGui::SameLine(0.0f, 18.0f);
            if (ImGui::SmallButton("Zero Offset")) {
                st.mouse_imu.reset();
                st.imu.rotation = glm::quat{1.0f, 0.0f, 0.0f, 0.0f};
                send_imu_now();
            }
            ImGui::EndGroup();
        }
        ImGui::EndChild();

        /* Card 3: IMU Telemetry */
        ImGui::BeginChild("CardTelemetry", ImVec2{0.0f, card_telem_h}, true);
        {
            glm::vec3 e = st.imu.euler_deg();
            sim_imu_pkt_t raw = st.imu.sample_raw_packet();
            ImGui::Text("IMU Telemetry");
            ImGui::Separator();
            if (ImGui::BeginTable("ImuTelemTbl", 2, ImGuiTableFlags_SizingStretchSame)) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::Text("Quat : w=%+.3f x=%+.3f y=%+.3f z=%+.3f",
                            st.imu.rotation.w, st.imu.rotation.x, st.imu.rotation.y, st.imu.rotation.z);
                ImGui::TableNextColumn();
                ImGui::Text("Euler: R=%+.1f° P=%+.1f° Y=%+.1f°", e.y, e.x, e.z);

                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::Text("Board a: (%+.2f, %+.2f, %+.2f) m/s²",
                            st.imu.accel_board.x, st.imu.accel_board.y, st.imu.accel_board.z);
                ImGui::TableNextColumn();
                ImGui::Text("Board g: (%+.2f, %+.2f, %+.2f) rad/s",
                            st.imu.gyro_board.x, st.imu.gyro_board.y, st.imu.gyro_board.z);

                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::Text("Raw a  : [%6d, %6d, %6d]", raw.ax, raw.ay, raw.az);
                ImGui::TableNextColumn();
                ImGui::Text("Raw g  : [%6d, %6d, %6d]   Mic: %s",
                            raw.gx, raw.gy, raw.gz,
                            st.cap_active_guest ? "REC" : (st.audio.capture_running() ? "IDLE" : "OFF"));

                ImGui::EndTable();
            }
        }
        ImGui::EndChild();
        ImGui::EndChild();
        ImGui::End();

        draw_serial_window(st);

        ImGui::Render();
        int dw = 0, dh = 0;
        SDL_GL_GetDrawableSize(win, &dw, &dh);
        pglViewport(0, 0, dw, dh);
        pglClearColor(0.06f, 0.08f, 0.10f, 1.0f);
        pglClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        SDL_GL_SwapWindow(win);

        if (!st.screenshot_path.empty()) {
            bool ready = st.wait_qemu_shot
                ? (st.vdec_frames.load() >= 60u || (SDL_GetTicks() > 42000u && st.fb_seq >= 15u))
                : (++frame_no >= st.screenshot_frames);
            if (ready) {
                std::vector<uint8_t> rgb(static_cast<size_t>(dw * dh * 3));
                pglPixelStorei(GL_PACK_ALIGNMENT, 1);
                pglReadPixels(0, 0, dw, dh, GL_RGB, GL_UNSIGNED_BYTE, rgb.data());
                write_ppm(st.screenshot_path, dw, dh, rgb);
                running = false;
            }
        }
    }

    if (st.mouse_imu_locked)
        SDL_SetRelativeMouseMode(SDL_FALSE);
#ifdef _WIN32
    stop_qemu(st);
#endif
    st.net.stop();
    st.vdec.stop();
    st.audio.stop();
    st.vp3d.shutdown();
    pglDeleteTextures(1, &disp_tex);
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplSDL2_Shutdown();
    ImGui::DestroyContext();
    SDL_GL_DeleteContext(gl_ctx);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}
