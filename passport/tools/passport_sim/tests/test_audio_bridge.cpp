#include "audio_bridge.h"
#include "audio_dsp.h"

#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <vector>

#define CHECK(cond, msg)                                                       \
    do {                                                                       \
        if (!(cond)) {                                                         \
            std::fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, msg); \
            return 1;                                                          \
        }                                                                      \
    } while (0)

static int test_spsc_basic_and_wrap()
{
    sim_audio::AudioSpscRing ring;
    ring.reset(16, 2);
    CHECK(ring.capacity_frames() == 16, "capacity should be 16");
    CHECK(ring.available_frames() == 0, "empty initially");

    std::vector<int16_t> in(12 * 2);
    for (int i = 0; i < 12; ++i) {
        in[i * 2 + 0] = static_cast<int16_t>(100 + i);
        in[i * 2 + 1] = static_cast<int16_t>(-100 - i);
    }
    CHECK(ring.push_frames(in.data(), 12) == 12, "push 12");

    std::vector<int16_t> out(8 * 2);
    CHECK(ring.pop_frames(out.data(), 8) == 8, "pop 8");
    for (int i = 0; i < 8; ++i) {
        CHECK(out[i * 2 + 0] == 100 + i, "L sample match");
        CHECK(out[i * 2 + 1] == -100 - i, "R sample match");
    }

    /* Push 12 frames across wrap boundary (4 still in ring -> max free 12) */
    CHECK(ring.push_frames(in.data(), 12) == 12, "push 12 wrapped");
    /* Overflow: 2 more frames must be dropped cleanly without corrupting ring */
    int16_t extra[4] = { 1, 2, 3, 4 };
    CHECK(ring.push_frames(extra, 2) == 0, "overflow pushes 0");
    CHECK(ring.dropped_frames() == 2, "overflow tracks 2 dropped");

    out.assign(16 * 2, 0);
    CHECK(ring.pop_frames(out.data(), 16) == 16, "pop all 16");
    for (int i = 0; i < 4; ++i) {
        CHECK(out[i * 2 + 0] == 108 + i, "tail L before wrap");
        CHECK(out[i * 2 + 1] == -108 - i, "tail R before wrap");
    }
    for (int i = 0; i < 12; ++i) {
        CHECK(out[(4 + i) * 2 + 0] == 100 + i, "wrapped L");
        CHECK(out[(4 + i) * 2 + 1] == -100 - i, "wrapped R");
    }
    CHECK(ring.pop_frames(out.data(), 4) == 0, "underrun returns 0");
    return 0;
}

static int test_spsc_multithread_stress()
{
    sim_audio::AudioSpscRing ring;
    ring.reset(4096, 2);
    constexpr uint32_t kTotalFrames = 300000;
    std::atomic<bool> ok{true};

    std::thread prod([&] {
        int16_t chunk[256 * 2];
        uint32_t seq = 0;
        while (seq < kTotalFrames && ok.load()) {
            size_t avail = ring.free_frames();
            if (avail == 0) {
                std::this_thread::yield();
                continue;
            }
            size_t n = std::min<size_t>(std::min<size_t>(256, avail), kTotalFrames - seq);
            for (size_t i = 0; i < n; ++i) {
                int16_t v = static_cast<int16_t>((seq + i) & 0x7FFF);
                chunk[i * 2 + 0] = v;
                chunk[i * 2 + 1] = static_cast<int16_t>(-v);
            }
            size_t pushed = ring.push_frames(chunk, n);
            seq += static_cast<uint32_t>(pushed);
        }
    });

    std::thread cons([&] {
        int16_t chunk[192 * 2];
        uint32_t seq = 0;
        while (seq < kTotalFrames) {
            size_t got = ring.pop_frames(chunk, 192);
            for (size_t i = 0; i < got; ++i) {
                int16_t exp = static_cast<int16_t>((seq + i) & 0x7FFF);
                if (chunk[i * 2 + 0] != exp || chunk[i * 2 + 1] != static_cast<int16_t>(-exp)) {
                    ok.store(false);
                    return;
                }
            }
            seq += static_cast<uint32_t>(got);
            if (got == 0) std::this_thread::yield();
        }
    });

    prod.join();
    cons.join();
    CHECK(ok.load(), "SPSC multithreaded ordering & stereo parity");
    CHECK(ring.dropped_frames() == 0, "no drops when producer retries");
    return 0;
}

static int test_pcm_conversions()
{
    /* S24_LE positive and negative (low 24 bits in 32-bit word, zero-extended and sign-extended) */
    int32_t s24[4] = {
        0x00400000, /* +0.5 -> +16384 */
        0x00C00000, /* -0.5 zero-extended high byte -> -16384 */
        static_cast<int32_t>(0xFFC00000u), /* -0.5 sign-extended -> -16384 */
        0x007FFF00, /* ~+1.0 -> +32767 */
    };
    int16_t out[4]{};
    sim_audio::convert_pcm_to_s16(reinterpret_cast<const uint8_t *>(s24), 2, 2, 24, out, 2);
    CHECK(out[0] == 16384, "S24 +0.5");
    CHECK(out[1] == -16384, "S24 -0.5 zero-ext");
    CHECK(out[2] == -16384, "S24 -0.5 sign-ext");
    CHECK(out[3] == 32767, "S24 +max");

    /* S32_LE */
    int32_t s32[2] = { 0x40000000, static_cast<int32_t>(0xC0000000u) };
    sim_audio::convert_pcm_to_s16(reinterpret_cast<const uint8_t *>(s32), 1, 2, 32, out, 2);
    CHECK(out[0] == 16384 && out[1] == -16384, "S32 conversion");

    /* Mono -> Stereo upmix */
    int16_t mono[3] = { 1000, -2000, 3000 };
    int16_t st[6]{};
    sim_audio::convert_pcm_to_s16(reinterpret_cast<const uint8_t *>(mono), 3, 1, 16, st, 2);
    CHECK(st[0] == 1000 && st[1] == 1000 && st[2] == -2000 && st[3] == -2000, "mono->stereo");
    return 0;
}

static int test_resampler()
{
    sim_audio::LinearResampler rs;
    rs.reset(96000, 48000, 2);
    std::vector<int16_t> in(960 * 2);
    for (int i = 0; i < 960; ++i) {
        int16_t s = static_cast<int16_t>(std::sin(2.0 * 3.141592653589793 * 1000.0 * i / 96000.0) * 20000.0);
        in[i * 2 + 0] = s;
        in[i * 2 + 1] = s;
    }
    std::vector<int16_t> out;
    size_t n = rs.process(in.data(), 960, out);
    CHECK(n >= 475 && n <= 482, "96k->48k frame count ~480");

    /* Verify RMS preserved */
    double sq = 0.0;
    for (size_t i = 0; i < out.size(); ++i) sq += double(out[i]) * double(out[i]);
    double rms = std::sqrt(sq / out.size());
    CHECK(rms > 12500.0 && rms < 15500.0, "96k->48k sine RMS ~14142");

    /* 44.1k -> 48k across multiple chunks */
    rs.reset(44100, 48000, 2);
    size_t total_out = 0;
    for (int c = 0; c < 10; ++c) {
        size_t got = rs.process(in.data(), 441, out);
        total_out += got;
    }
    CHECK(total_out >= 4750 && total_out <= 4820, "44.1k->48k 100ms frame count ~4800");
    return 0;
}

static int test_wasapi_lifecycle_and_concurrency()
{
    AudioBridge ab;
    auto pb = ab.playback_devices();
    auto cap = ab.capture_devices();
    std::printf("AudioBridge devices: playback=%zu capture=%zu\n", pb.size(), cap.size());
    for (size_t i = 0; i < pb.size(); ++i)
        std::printf("  PB[%zu]%s: %s\n", i, pb[i].is_default ? "*" : " ", pb[i].name.c_str());

    if (pb.empty()) {
        std::printf("SKIP WASAPI live test (no playback devices)\n");
        return 0;
    }

    std::printf("  5a: start_playback 48k S16 (idx=%d)...\n", ab.selected_playback_idx());
    CHECK(ab.start_playback(ab.selected_playback_idx(), 48000, 2, 16), "WASAPI open 48k S16");
    std::printf("  5b: running=%d err='%s'\n", ab.running() ? 1 : 0, ab.last_error().c_str());
    CHECK(ab.running(), "playback running");

    /* Fast-path reconfigure (24-bit, 96kHz, 44.1kHz, mono) must NOT fail or drop running state */
    std::printf("  5c: fast reconfigs...\n");
    CHECK(ab.start_playback(ab.selected_playback_idx(), 48000, 2, 24), "reconfig 48k S24");
    CHECK(ab.start_playback(ab.selected_playback_idx(), 96000, 2, 24), "reconfig 96k S24");
    CHECK(ab.start_playback(ab.selected_playback_idx(), 44100, 1, 16), "reconfig 44.1k mono S16");
    CHECK(ab.running(), "still running after reconfigs");

    /* Concurrent producer + reconfig + UI status reads */
    std::printf("  5d: concurrent stress...\n");
    std::atomic<bool> done{false};
    std::thread cfg_th([&] {
        const uint32_t rates[] = { 48000, 44100, 96000, 88200, 32000 };
        const uint16_t bits[] = { 16, 24, 32 };
        for (int i = 0; i < 40; ++i) {
            ab.start_playback(ab.selected_playback_idx(), rates[i % 5], (i % 2) ? 1 : 2, bits[i % 3]);
            ab.set_volume(0.1f + 0.01f * (i % 20));
            (void)ab.fill_ratio();
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        done.store(true);
    });

    std::vector<uint8_t> pcm(512 * 2 * 4, 0);
    while (!done.load()) {
        ab.push_pcm_bytes(pcm.data(), 512 * 2 * 2, 2, 16);
        ab.push_pcm_bytes(pcm.data(), 512 * 2 * 4, 2, 24);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    cfg_th.join();
    std::printf("  5e: stopping (pushed=%llu)...\n", static_cast<unsigned long long>(ab.frames_pushed()));
    CHECK(ab.running(), "running after concurrent stress");
    CHECK(ab.frames_pushed() > 0, "frames pushed > 0");
    ab.stop_playback();
    std::printf("  5f: stopped\n");
    CHECK(!ab.running(), "stopped cleanly");
    return 0;
}

int main()
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::printf("[1] spsc_basic\n");
    if (test_spsc_basic_and_wrap()) return 1;
    std::printf("[2] spsc_mt\n");
    if (test_spsc_multithread_stress()) return 1;
    std::printf("[3] pcm_conv\n");
    if (test_pcm_conversions()) return 1;
    std::printf("[4] resampler\n");
    if (test_resampler()) return 1;
    std::printf("[5] wasapi\n");
    if (test_wasapi_lifecycle_and_concurrency()) return 1;
    std::printf("PASS: test_audio_bridge\n");
    return 0;
}
