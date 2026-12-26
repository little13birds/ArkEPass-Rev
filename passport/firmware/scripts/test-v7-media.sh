#!/usr/bin/env bash
# Run on the Linux builder after the base ARM application build.
set -euo pipefail
cd "$(dirname "$0")/.."
root=$PWD
a=$root/upstream/epass-applications/applications
cm=$root/build/tools/cmake-3.28.6-linux-x86_64/bin
cd "$root/build"
mkdir -p v7-native
cd v7-native
cat > CMakeLists.txt <<EOF
cmake_minimum_required(VERSION 3.10)
project(v7_core C)
include(CTest)
add_compile_options(-Wall -Wextra -Werror -std=c11)
add_subdirectory("$a/common/epass_storage" storage)
add_executable(editor "$a/common/epass_nav/tests/editor_test.c")
target_include_directories(editor PRIVATE "$a/common/epass_nav" "$a/../hal/include")
add_test(NAME editor COMMAND editor)
EOF
"$cm/cmake" -S . -B out >/dev/null
"$cm/cmake" --build out -j8
"$cm/ctest" --test-dir out --output-on-failure
cd "$root"
"$cm/cmake" --build build/firmware/apps-arm --target sonix_music recorder video_player -j20 >build/logs/v7-build.log 2>&1 || { tail -32 build/logs/v7-build.log; exit 1; }
grep -Ei "warning:|Built target (sonix_music|recorder|video_player)$" build/logs/v7-build.log | tail -12

sys=$root/build/a3.0-rc2-lf/target
host=$root/build/a3.0-rc2-lf/host
inc=$host/arm-buildroot-linux-musleabi/sysroot/usr/include
libs=$root/build/firmware/apps-arm/applications
qemu=$root/build/host-debs/root/usr/bin/qemu-arm
out=$(mktemp -d "$root/build/v7-smoke.XXXXXX")
echo "Output: $out"
cd "$out"
# Native process/lease regression: same session PID across detach and reattach.
cc -Wall -Wextra -Werror -I"$a/sonix_music/src/app" -I"$a/common/epass_storage" \
    "$a/sonix_music/tests/background_session.c" "$a/sonix_music/src/app/sonix_session.c" -o background-session
python3 - <<'PY_SESSION'
from pathlib import Path
import subprocess

def run(arg):
    subprocess.run(["./background-session", arg], check=True, timeout=8,
                   stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                   stderr=subprocess.DEVNULL)
try:
    run("free")
    run("run")
    pid, n = Path("session-state").read_text().split()
    assert n == "1"
    run("busy")
    run("run")
    assert Path("session-state").read_text().split() == [pid, "2"]
    run("busy")
    run("stop")
    run("free")
    print("PASS: background session retained PID, blocked competing audio, reattached, released on stop")
finally:
    run("stop")
PY_SESSION
cc -Wall -Werror -I"$a/imu_cube/src" "$a/imu_cube/tests/test_attitude.c" "$a/imu_cube/src/attitude.c" -lm -o motion-test
./motion-test
cc -O2 -ffunction-sections -fdata-sections -Wl,--gc-sections -I"$a/common/epass_game/include" -I"$a/common/epass_storage" "$a/imu_cube/tests/keys.c" "$a/imu_cube/src/attitude.c" -lm -o keys-test
./keys-test
libsrc=$a/sonix_music/src/library
cc -O2 -ffunction-sections -fdata-sections -Wl,--gc-sections -I"$a/common/epass_storage" -I"$a/common/epass_catalog" -I"$a/common/epass_nav" \
    "$libsrc/library.c" "$libsrc/test_playlist.c" "$a/common/epass_storage/epass_storage.c" "$a/common/epass_catalog/epass_catalog.c" -pthread -o playlist-test
mkdir playlist && (cd playlist && ../playlist-test)
cc -O2 -ffunction-sections -fdata-sections -Wl,--gc-sections -I"$a/common/epass_storage" -I"$a/common/epass_catalog" -I"$a/common/epass_nav" -I"$a/sonix_music/src/audio" -I"$a/sonix_music/src/media" -I"$inc/lvgl" \
   "$libsrc/library.c" "$libsrc/test_cue_library.c" "$libsrc/tags.c" "$libsrc/text_conv.c" \
   "$libsrc/search_dict.c" "$libsrc/search_key.c" "$libsrc/state.c" \
   "$a/common/epass_storage/epass_storage.c" "$a/common/epass_storage/epass_cue.c" "$a/common/epass_catalog/epass_catalog.c" -pthread -lm -o cue-library-test
mkdir cue-library && (cd cue-library && ../cue-library-test)
cc -Wall -Wextra -Werror "$a/video_player/tests/subtitles.c" -o srt-test
./srt-test
# The target interpreter symlink is absolute. Keep the target untouched.
mkdir -p "$out/loader/lib"
ln -s "$sys/lib/libc.so" "$out/loader/lib/ld-musl-arm.so.1"
run_arm() {
    timeout -k 2 60 "$qemu" -L "$out/loader" -E "LD_LIBRARY_PATH=$sys/lib:$sys/usr/lib" "$@"
}
# Resolve the installed font relative to the executable, regardless of the app suffix.
music=$(python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))["executable"]["file"])' "$a/sonix_music/appconfig.json")
cp "$libs/sonix_music/$music" "$a/sonix_music/font.otf" .
unset SONIX_FONT_PATH
if [[ -f "$root/build/cue-real/album.cue" ]]; then export SONIX_CUE_REAL="$root/build/cue-real/album.cue"; fi
run_arm "./$music" --snapshot guide-flow guide.raw
run_arm "./$music" --snapshot transient transient.raw
run_arm "./$music" --snapshot settings-flow settings-flow.raw
run_arm "./$music" --snapshot settings settings.raw
run_arm "./$music" --snapshot tools-flow tools.raw
if [[ -f "$root/build/cue-real/font.otf" ]]; then export SONIX_FONT_PATH="$root/build/cue-real/font.otf"; fi
run_arm "./$music" --snapshot background-menu background-menu.raw
run_arm "./$music" --snapshot ab-editor ab-editor.raw
run_arm "./$music" --snapshot cue-markers cue-markers.raw
run_arm "./$music" --snapshot cue-single cue-single.raw
run_arm "./$music" --snapshot recorder-player recorder-player.raw
run_arm "./$music" --snapshot recorder-play-menu recorder-play-menu.raw
run_arm "./$music" --snapshot recorder-marker-edit recorder-marker-edit.raw
if [[ -n "${SONIX_CUE_REAL:-}" ]]; then
    run_arm "./$music" --snapshot cue-library cue-library.raw
    run_arm "./$music" --snapshot cue-details cue-details.raw
    run_arm "./$music" --snapshot cue-whole-details cue-whole-details.raw
fi
unset SONIX_FONT_PATH
common=(-Wall -Wextra -Werror -D_FILE_OFFSET_BITS=64 -O2 -ffunction-sections -fdata-sections
        -Wl,--gc-sections -DFONT_BODY_PATH="\"$sys/usr/share/fonts/epass/SourceHanSansSC-Regular.otf\""
        -I"$a/common/epass_nav" -I"$a/common/epass_storage" -I"$a/common/epass_catalog" -I"$a/../hal/include" -I"$inc/libdrm" -I"$inc/lvgl")
nav=("$libs/common/epass_nav/libepass_nav.a" "$libs/common/epass_storage/libepass_storage.a" "$libs/common/epass_catalog/libepass_catalog.a")
"$host/bin/arm-linux-gcc" "${common[@]}" -I"$a/video_player/src" "$a/video_player/tests/ui_flow.c" "${nav[@]}" -llvgl -lm -lpthread -o video-test
run_arm ./video-test
mkdir recorder
cd recorder
echo ' 0 [Passport]: Passport-TAC5242' >cards
app=$a/recorder
sh "$app/tests/power.sh" "$app"
lib=$libs/sonix_music
# Scale only the test fixture's minute to a second, leaving the firmware unchanged.
sed 's/rate \* 60 \* interval/rate/;s/\* 60 \* rate/\* rate/' "$app/audio.c" >audio.c
"$host/bin/arm-linux-gcc" "${common[@]}" -DREC_TEST -DREC_DIR='"clips"' \
    -I"$app" -I"$a/image_viewer/src/port" -I"$a/sonix_music/src/audio" -I"$a/sonix_music/src/media" -I"$inc/lvgl" \
    "$app/tests/ui_flow.c" audio.c "$app/storage.c" -Wl,--wrap=fopen,--wrap=ioctl \
    "$lib/libepass_playback.a" "${nav[@]}" "$lib/libsonix_music_decode.a" \
    "$lib/libsonix_music_mad.a" "$lib/libsonix_music_tremor.a" "$lib/vendor/opus/libopus.a" \
    "$lib/vendor/faad2/libfaad_fixed.a" -ltinyalsa -llvgl -lm -lpthread -o recorder-test
run_arm ./recorder-test
python3 - "$out" <<'PY_PNG'
from pathlib import Path
import struct, sys, zlib

root = Path(sys.argv[1])
files = [root / "background-menu.raw", root / "ab-editor.raw", root / "cue-markers.raw", root / "cue-single.raw", root / "recorder/marker-menu.raw", root / "recorder-player.raw", root / "recorder-play-menu.raw", root / "recorder-marker-edit.raw"]
for name in ("cue-library", "cue-details", "cue-whole-details"):
    raw = root / (name + ".raw")
    if raw.exists(): files.append(raw)
for raw in files:
    data = raw.read_bytes()
    width, height = 360, 640
    assert len(data) == width * height * 2, raw
    rows = bytearray()
    for y in range(height):
        rows.append(0)
        for x in range(width):
            p = struct.unpack_from("<H", data, 2 * (y * width + x))[0]
            rows.extend(((p >> 11) * 255 // 31, ((p >> 5) & 63) * 255 // 63, (p & 31) * 255 // 31))
    def chunk(tag, payload):
        return struct.pack(">I", len(payload)) + tag + payload + struct.pack(">I", zlib.crc32(tag + payload))
    png = bytes.fromhex("89504e470d0a1a0a")
    png += chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b"")
    raw.with_suffix(".png").write_bytes(png)
    print(raw.with_suffix(".png"))
PY_PNG
echo "PASS: v7 media smoke tests"
printf '%s\n' "$out" > "$root/build/v7-last-smoke"
