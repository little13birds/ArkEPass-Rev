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
run_arm "./$music" --snapshot settings-flow settings-flow.raw
run_arm "./$music" --snapshot settings settings.raw
run_arm "./$music" --snapshot tools-flow tools.raw
common=(-Wall -Wextra -Werror -D_FILE_OFFSET_BITS=64 -O2 -ffunction-sections -fdata-sections
        -Wl,--gc-sections -DFONT_BODY_PATH="\"$sys/usr/share/fonts/epass/SourceHanSansSC-Regular.otf\""
        -I"$a/common/epass_nav" -I"$a/common/epass_storage" -I"$a/../hal/include" -I"$inc/libdrm" -I"$inc/lvgl")
nav=("$libs/common/epass_nav/libepass_nav.a" "$libs/common/epass_storage/libepass_storage.a")
"$host/bin/arm-linux-gcc" "${common[@]}" -I"$a/video_player/src" "$a/video_player/tests/ui_flow.c" "${nav[@]}" -llvgl -lm -lpthread -o video-test
run_arm ./video-test
mkdir recorder
cd recorder
echo ' 0 [Passport]: Passport-TAC5242' >cards
app=$a/recorder
lib=$libs/sonix_music
# Scale only the test fixture's minute to a second, leaving the firmware unchanged.
sed 's/rate \* 60 \* interval/rate/;s/\* 60 \* rate/\* rate/' "$app/audio.c" >audio.c
"$host/bin/arm-linux-gcc" "${common[@]}" -DREC_TEST -DREC_DIR='"clips"' \
    -I"$app" -I"$a/image_viewer/src/port" -I"$a/sonix_music/src/audio" \
    "$app/tests/ui_flow.c" audio.c "$app/storage.c" -Wl,--wrap=fopen,--wrap=ioctl \
    "$lib/libepass_playback.a" "${nav[@]}" "$lib/libsonix_music_decode.a" \
    "$lib/libsonix_music_mad.a" "$lib/libsonix_music_tremor.a" "$lib/vendor/opus/libopus.a" \
    "$lib/vendor/faad2/libfaad_fixed.a" -ltinyalsa -llvgl -lm -lpthread -o recorder-test
run_arm ./recorder-test
echo "PASS: v7 media smoke tests"
printf '%s\n' "$out" > "$root/build/v7-last-smoke"
