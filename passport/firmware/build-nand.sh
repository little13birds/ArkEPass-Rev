#!/usr/bin/env bash
set -euo pipefail

if [[ $# -lt 2 || $# -gt 3 || $1 != --rev ||
      ( $# == 3 && $3 != --with-imu && $3 != --with-apps ) ]]; then
    echo "Usage: $0 --rev rev1|rev2 [--with-imu|--with-apps]" >&2
    exit 2
fi
rev=$2
case "$rev" in
    rev1|rev2) ;;
    *) echo "Unknown board revision: $rev" >&2; exit 2 ;;
esac
root=$(cd -- "$(dirname -- "$0")/.." && pwd)
stock="$root/build/a3.0-rc2-lf"
host="$stock/host"
dest="$root/build/firmware"
shopt -s nullglob
sd_builds=("$dest"/a3.0-rc2-"$rev"-20*)
if (( ${#sd_builds[@]} == 0 )); then
    echo "Build the validated SD profile first for $rev." >&2
    exit 1
fi
sd=${sd_builds[-1]}
export PATH="$host/bin:$host/sbin:$PATH"
work=$(mktemp -d "$dest/.nand-$rev.XXXXXXXX")
trap 'rm -rf -- "$work"' EXIT
mkdir "$work/out"
app_stage=""
motion_module=""
suffix=""
if [[ $# == 3 ]]; then
    cmake=cmake
    bundled="$root/build/tools/cmake-3.28.6-linux-x86_64/bin/cmake"
    if [[ -x "$bundled" ]]; then
        cmake=$bundled
    fi
    apps="$root/upstream/epass-applications"
    app_stage="$work/app-stage"
    source="$apps/applications/imu_cube"
    build="$dest/imu-cube-arm"
    targets=(imu_cube)
    suffix="-imu"
    if [[ $3 == --with-apps ]]; then
        source=$apps
        build="$dest/apps-arm"
        targets+=(wallpaper_3d sonix_music video_player recorder ebook_reader emulator)
        suffix="-apps"
        drm_app_build="$stock/build/epass_drm_app-da86dacbb492e3df4c5e10d601cf140d8cf622a9"
    fi
    "$cmake" -S "$source" -B "$build" \
        -DCMAKE_TOOLCHAIN_FILE="$host/share/buildroot/toolchainfile.cmake" \
        -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF
    "$cmake" --build "$build" --target "${targets[@]}" -j"${JOBS:-24}"
    if [[ $3 == --with-apps && -d "$drm_app_build" ]]; then
        dynamic_patch="$root/firmware/prts-wallpaper-dynamic.patch"
        # The dynamic extension touches fields introduced by assets_patch.
        # Restore its predecessor before the existing patch-presence checks.
        if patch --dry-run --silent -R -p1 -d "$drm_app_build" <"$dynamic_patch" >/dev/null 2>&1; then
            patch --silent -R -p1 -d "$drm_app_build" <"$dynamic_patch"
        fi
        grid_patch="$root/firmware/prts-wallpaper-grid.patch"
        grid_ui_patch="$root/firmware/prts-wallpaper-grid-ui.patch"
        assets_patch="$root/firmware/prts-wallpaper-assets.patch"
        if ! patch --dry-run --silent -R -p1 -d "$drm_app_build" <"$assets_patch" >/dev/null 2>&1 &&
           ! patch --dry-run --silent -R -p1 -d "$drm_app_build" <"$grid_ui_patch" >/dev/null 2>&1; then
            if ! patch --dry-run --silent -R -p1 -d "$drm_app_build" <"$grid_patch" >/dev/null 2>&1; then
                launcher_patch="$root/firmware/prts-wallpaper-audio.patch"
                if ! patch --dry-run --silent -R -p1 -d "$drm_app_build" <"$launcher_patch" >/dev/null 2>&1; then
                    patch --dry-run -p1 -d "$drm_app_build" <"$launcher_patch"
                    patch -p1 -d "$drm_app_build" <"$launcher_patch"
                fi
                patch --dry-run -p1 -d "$drm_app_build" <"$grid_patch"
                patch -p1 -d "$drm_app_build" <"$grid_patch"
            fi
            patch --dry-run -p1 -d "$drm_app_build" <"$grid_ui_patch"
            patch -p1 -d "$drm_app_build" <"$grid_ui_patch"
        fi
        if ! patch --dry-run --silent -R -p1 -d "$drm_app_build" <"$assets_patch" >/dev/null 2>&1; then
            patch --dry-run --forward -p1 -d "$drm_app_build" <"$assets_patch"
            patch --forward -p1 -d "$drm_app_build" <"$assets_patch"
        fi
        order_patch="$root/firmware/prts-app-order.patch"
        if ! patch --dry-run --silent -R -p1 -d "$drm_app_build" <"$order_patch" >/dev/null 2>&1; then
            patch --forward -p1 -d "$drm_app_build" <"$order_patch"
        fi
        scan_patch="$root/firmware/prts-app-scan.patch"
        if ! patch --dry-run --silent -R -p1 -d "$drm_app_build" <"$scan_patch" >/dev/null 2>&1; then
            patch --forward -p1 -d "$drm_app_build" <"$scan_patch"
        fi
        screen_patch="$root/firmware/prts-screen.patch"
        if ! patch --dry-run --silent -R -p1 -d "$drm_app_build" <"$screen_patch" >/dev/null 2>&1; then
            patch --forward -p1 -d "$drm_app_build" <"$screen_patch"
        fi
        manager_patch="$root/firmware/prts-wallpaper-manager.patch"
        if ! patch --dry-run --silent -R -p1 -d "$drm_app_build" <"$manager_patch" >/dev/null 2>&1; then
            patch --dry-run --forward -p1 -d "$drm_app_build" <"$manager_patch"
            patch --forward -p1 -d "$drm_app_build" <"$manager_patch"
        fi
        credit_patch="$root/firmware/prts-project-credit.patch"
        if ! patch --dry-run --silent -R -p1 -d "$drm_app_build" <"$root/firmware/prts-credit-compact.patch" >/dev/null 2>&1 &&
           ! patch --dry-run --silent -R -p1 -d "$drm_app_build" <"$credit_patch" >/dev/null 2>&1; then
            patch --dry-run --forward -p1 -d "$drm_app_build" <"$credit_patch"
            patch --forward -p1 -d "$drm_app_build" <"$credit_patch"
        fi
        compact_patch="$root/firmware/prts-credit-compact.patch"
        if ! patch --dry-run --silent -R -p1 -d "$drm_app_build" <"$compact_patch" >/dev/null 2>&1; then
            patch --dry-run --forward -p1 -d "$drm_app_build" <"$compact_patch"
            patch --forward -p1 -d "$drm_app_build" <"$compact_patch"
        fi
        large_mp4_patch="$root/firmware/prts-mp4-large-file.patch"
        if ! patch --dry-run --silent -R -p1 -d "$drm_app_build" <"$large_mp4_patch" >/dev/null 2>&1; then
            patch --dry-run --forward -p1 -d "$drm_app_build" <"$large_mp4_patch"
            patch --forward -p1 -d "$drm_app_build" <"$large_mp4_patch"
        fi
        patch --dry-run --forward -p1 -d "$drm_app_build" <"$dynamic_patch"
        patch --forward -p1 -d "$drm_app_build" <"$dynamic_patch"
        launch_quote_patch="$root/firmware/prts-app-launch-quote.patch"
        if ! patch --dry-run --silent -R -p1 -d "$drm_app_build" <"$launch_quote_patch" >/dev/null 2>&1; then
            patch --dry-run --forward -p1 -d "$drm_app_build" <"$launch_quote_patch"
            patch --forward -p1 -d "$drm_app_build" <"$launch_quote_patch"
        fi
        faad_build="$build/applications/sonix_music/vendor/faad2"
        "$cmake" -S "$drm_app_build" -B "$drm_app_build" \
            -DPASSPORT_AUDIO_APP_SOURCE="$apps/applications" -DPASSPORT_FAAD_BUILD="$faad_build"
        "$cmake" --build "$drm_app_build" --target app_360 app_720 -j"${JOBS:-24}"
    fi
    for target in "${targets[@]}"; do
        install_build=$build
        if [[ $3 == --with-apps ]]; then
            install_build="$build/applications/$target"
        fi
        "$cmake" --install "$install_build" --strip --prefix "$app_stage"
    done
    linux="$stock/build/linux-5.4.99"
    motion_src="$linux/drivers/iio/imu/st_lsm6dsx"
    mkdir "$work/motion"
    cp "$motion_src/"{st_lsm6dsx.h,st_lsm6dsx_core.c,st_lsm6dsx_buffer.c,st_lsm6dsx_shub.c} "$work/motion/"
    patch --directory "$work/motion" -p1 <"$root/firmware/st-lsm6ds3trc-motion.patch"
    printf '%s\n' 'obj-m := st_lsm6dsx.o' \
        'st_lsm6dsx-y := st_lsm6dsx_core.o st_lsm6dsx_buffer.o st_lsm6dsx_shub.o' >"$work/motion/Makefile"
    make -C "$linux" -j"${JOBS:-24}" ARCH=arm CROSS_COMPILE="$host/bin/arm-linux-" \
        M="$work/motion" modules
    motion_module="$work/motion/st_lsm6dsx.ko"
    "$host/bin/arm-linux-strip" --strip-debug "$motion_module"
fi
(
    cd "$sd"
    sha256sum -c SHA256SUMS
)
# The SD container holds the exact rev-specific root filesystem and modules.
debugfs -R "dump /rootfs.squashfs $work/rootfs.squashfs" "$sd/rootfs.ext4"
test -s "$work/rootfs.squashfs"
cp "$root/../board/rhodesisland/epass/scripts/ubinize-rootfs.cfg" "$work/"
(
    cd "$work"
    fakeroot -- bash -e -c '
        unsquashfs -no-progress -strict-errors -d rootfs rootfs.squashfs
        if [[ -n "$2" && -n "$5" && -x "$5/app_360" && -x "$5/app_720" ]]; then
            python3 "$6" rootfs/preinit "$2" --wallpaper-audio
        elif [[ -n "$2" ]]; then
            python3 "$6" rootfs/preinit "$2"
        else
            python3 "$6" rootfs/preinit
        fi
        sh -n rootfs/preinit
        install -D -m 0644 "$7/NOTICE.md" rootfs/usr/share/doc/arkepass-rev/NOTICE.md
        install -m 0644 "$7/../upstream/epass-applications/applications/ebook_reader/vendor/crengine-ng/LICENSE" rootfs/usr/share/doc/arkepass-rev/COPYING.crengine-ng
        if [[ -n "$5" && -f "$5/COPYING" ]]; then
            install -m 0644 "$5/COPYING" rootfs/usr/share/doc/arkepass-rev/COPYING.launcher
        fi
        install -m 0755 "$7/sdmount" rootfs/usr/sbin/sdmount
        install -m 0755 "$4/../build/dosfstools-4.1/src/fsck.fat" rootfs/sbin/fsck.fat
        "$4/bin/arm-linux-strip" --strip-unneeded rootfs/sbin/fsck.fat
        # S01app runs before mdev initial_scan. Only the startup call checks the card.
        sed -i "0,/^    remount_sd$/s|^    remount_sd$|    /usr/sbin/sdmount boot > /dev/null 2>\&1|" rootfs/etc/init.d/S01app
        grep -Fq "/usr/sbin/sdmount boot" rootfs/etc/init.d/S01app
        sh -n rootfs/usr/sbin/sdmount
        python3 "$7/patch-audio-session-supervisor.py" rootfs/etc/init.d/S01app
        sh -n rootfs/etc/init.d/S01app
        test -x rootfs/sbin/fsck.fat
        test "$(cat rootfs/etc/passport-revision)" = "$1"
        test -f rootfs/lib/modules/5.4.99/kernel/sound/soc/codecs/passport-tac5242.ko
        test -x rootfs/etc/init.d/S18passport-hw
        test -x rootfs/etc/init.d/S17passport-screen && test -x rootfs/usr/bin/passport-screen || exit 1
        if [[ -n "$2" ]]; then
            # RC2 chmods applications while scanning. A versioned path avoids
            # selecting an old binary copied into the persistent overlay.
            # Replace the old player with the single staged v6 player.
            for old_player in rootfs/app/music_player-v*; do
                [[ -d "$old_player" ]] && rm -rf -- "$old_player"
            done
            for old_sonix in rootfs/app/sonix_music-v*; do
                [[ -d "$old_sonix" ]] && rm -rf -- "$old_sonix"
            done
            test -z "$(find rootfs/app -maxdepth 1 -name "music_player-v*" -print -quit)"
            # Emulator ships two shared cores and license files beside its executable.
            if [[ -d "$2/emulator" ]]; then
                application="rootfs/app/emulator"
                install -d -m 0755 "$application" "$application/licenses"
                install -m 0755 "$2/emulator/emulator" "$application/"
                install -m 0644 "$2/emulator/gambatte_libretro.so" \
                    "$2/emulator/quicknes_libretro.so" \
                    "$2/emulator/gpsp_libretro.so" "$application/"
                install -m 0644 "$2/emulator/appconfig.json" "$2/emulator/icon.png" \
                    "$2/emulator/README.md" "$2/emulator/LICENSES.md" \
                    "$2/emulator/NOTICES.md" "$application/"
                install -m 0644 "$2/emulator/licenses/"* "$application/licenses/"
                chown -R 0:0 "$application"
                for file in emulator gambatte_libretro.so quicknes_libretro.so \
                            gpsp_libretro.so \
                            appconfig.json icon.png; do
                    cmp "$2/emulator/$file" "$application/$file"
                done
                printf "Verified app and assets at /app/emulator\n"
            fi
            for staged in "$2"/*; do
                [[ "$staged" == "$2/emulator" ]] && continue
                executable=$(python3 -c "import json,re,sys; app=json.load(open(sys.argv[1])); name=app[\"executable\"][\"file\"]; assert re.fullmatch(r\"(imu_cube|wallpaper_3d|sonix_music|video_player|recorder|ebook_reader)-v[1-9][0-9]*\", name) and name.endswith(\"-v{}\".format(app[\"app_ver\"])); print(name)" "$staged/appconfig.json")
                if [[ "$executable" == sonix_music-v* ]]; then
                    test "$(python3 -c "import json,sys; print(json.load(open(sys.argv[1]))[\"name\"])" "$staged/appconfig.json")" = "音乐播放器"
                fi
                if [[ "$executable" == video_player-v* ]]; then
                    rm -rf -- rootfs/app/video_player
                    for old_video in rootfs/app/video_player-v*; do
                        [[ -d "$old_video" ]] && rm -rf -- "$old_video"
                    done
                    test -f rootfs/usr/lib/libtinyalsa.so.1
                    test -f rootfs/usr/lib/liblvgl.so.9
                fi
                if [[ "$executable" == ebook_reader-v* ]]; then
                    # The stock image ships the old handwritten ebook_reader v1 with
                    # the same UUID and a .txt extension mapping; it must not
                    # compete with the new ebook_reader-v2 in the launcher.
                    rm -rf -- rootfs/app/ebook_reader
                    for old_ebook in rootfs/app/ebook_reader-v*; do
                        [[ -d "$old_ebook" ]] && rm -rf -- "$old_ebook"
                    done
                    test ! -e rootfs/app/ebook_reader
                    test -f rootfs/usr/lib/libstdc++.so.6
                    test -f rootfs/usr/share/doc/arkepass-rev/COPYING.crengine-ng
                fi
                application="rootfs/app/$executable"
                install -d -m 0755 "$application"
                install -m 0755 "$staged/$executable" "$application/"
                install -m 0644 "$staged/appconfig.json" "$staged/icon.png" "$application/"
                if [[ -f "$staged/font.otf" ]]; then
                    install -m 0644 "$staged/font.otf" "$application/"
                fi
                if [[ -f "$staged/miniaudio-LICENSE" ]]; then
                    install -m 0644 "$staged/miniaudio-LICENSE" "$application/"
                    test -f rootfs/usr/lib/libtinyalsa.so.1
                    test -f rootfs/usr/lib/liblvgl.so.9
                fi
                if [[ -f "$staged/LICENSE.Sonix" ]]; then
                    install -m 0644 "$staged/LICENSE.Sonix" "$staged/LICENSE.font" "$application/"
                fi
                chown -R 0:0 "$application"
                for file in "$executable" appconfig.json icon.png; do
                    cmp "$staged/$file" "$application/$file"
                done
                if [[ "$executable" == sonix_music-v* ]]; then
                    ln -sf "/app/$executable/$executable" rootfs/usr/bin/passport-music
                fi
                printf "Verified app and assets at /app/%s\n" "$executable"
            done
            driver=rootfs/lib/modules/5.4.99/kernel/drivers/iio/imu/st_lsm6dsx/st_lsm6dsx.ko
            test -f "$driver"
            install -m 0644 "$3" "$driver"
            chown 0:0 "$driver"
            cmp "$3" "$driver"
            "$4/sbin/depmod" -a -b rootfs 5.4.99
            grep "st_lsm6dsx_spi.ko:.*st_lsm6dsx.ko" rootfs/lib/modules/5.4.99/modules.dep
            if [[ -n "$5" && -x "$5/app_360" && -x "$5/app_720" ]]; then
                for bin in app_360 app_720; do
                    install -m 0755 "$5/$bin" "rootfs/root/$bin"
                    "$4/bin/arm-linux-strip" --strip-unneeded "rootfs/root/$bin"
                    chown 0:0 "rootfs/root/$bin"
                    test -x "rootfs/root/$bin"
                done
                printf "Verified launcher binaries at /root/app_{360,720}\n"
            fi
        fi
        mkfs.ubifs -x lzo -F -m 2048 -e 126976 -c 199 -o rootfs_ubifs.img -r rootfs
        ubinize -o out/rootfs_ubi.img -m 2048 -p 131072 -O 2048 -s 2048 ubinize-rootfs.cfg
    ' _ "$rev" "$app_stage" "$motion_module" "$host" "${drm_app_build:-}" "$root/firmware/patch-preinit-music-v6.py" "$root/firmware"
)
# Build the FIT from the current kernel, including local display driver fixes.
cp "$stock/images/kernel.its" "$work/kernel.its"
cp "$stock/build/linux-5.4.99/arch/arm/boot/zImage" "$work/zImage"
(
    cd "$work"
    mkimage -f kernel.its kernel.itb
)
python3 - "$sd/dtbs.itb" "$work/kernel.itb" "$work/out" <<'PY'
from pathlib import Path
import struct
import sys

tree, kernel, output = map(Path, sys.argv[1:])
trees = tree.read_bytes()
code = kernel.read_bytes()
for data, limit in ((trees, 0x100000), (code, 0x500000)):
    assert len(data) <= limit
    magic, size = struct.unpack_from(">II", data)
    assert magic == 0xd00dfeed and size == len(data)
(output / "boot.itb").write_bytes(trees + b"\xff" * (0x100000 - len(trees)) + code)
ubi = (output / "rootfs_ubi.img").read_bytes()
eraseblock = 0x20000
assert len(ubi) % eraseblock == 0 and len(ubi) <= 0x1c00000
blocks = [ubi[n:n + eraseblock] for n in range(0, len(ubi), eraseblock)]
for block in blocks:
    assert block[:4] == b"UBI#" and block[2048:2052] == b"UBI!"
    assert struct.unpack_from(">II", block, 16) == (2048, 4096)
assert b"rootfs\0" in blocks[0][4096:4096 + 172]
PY
(
    cd "$work/out"
    sha256sum boot.itb rootfs_ubi.img > SHA256SUMS
    sha256sum -c SHA256SUMS
)
final="$dest/a3.0-rc2-$rev-nand$suffix-$(date +%Y%m%d-%H%M%S)"
mv -T --no-clobber -- "$work/out" "$final"
test ! -e "$work/out"
printf 'Verified NAND images: %s\n' "$final"
