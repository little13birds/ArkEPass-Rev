#!/usr/bin/env python3
"""Immutable unified image packer (runs on Linux build host).

Builds apps/ + launcher/ + st_lsm6dsx.ko into ONE staging/ directory,
records real Git SHAs + binary SHA-256s in release-manifest.json, and
packs BOTH:
  1. Hardware NAND images: boot.itb + rootfs_ubi.img + SHA256SUMS
  2. QEMU simulator rootfs: qemu-rootfs.ext4 (from the EXACT same rootfs tree)
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
from datetime import datetime, timezone
from pathlib import Path

SCRIPT_DIR = Path(__file__).resolve().parent
sys.path.insert(0, str(SCRIPT_DIR))
import gen_guide_shots  # noqa: E402


def run(cmd: list[str], *, cwd: Path | None = None, env: dict[str, str] | None = None) -> None:
    print("+", " ".join(str(c) for c in cmd), flush=True)
    subprocess.run(cmd, cwd=cwd, env=env, check=True)


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def verify_sha256sums(directory: Path) -> None:
    sums = directory / "SHA256SUMS"
    for line in sums.read_text(encoding="utf-8").splitlines():
        line = line.strip()
        if not line:
            continue
        expected, rel = line.split(None, 1)
        rel = rel.lstrip("*")
        actual = sha256_file(directory / rel)
        if actual != expected:
            raise RuntimeError(f"SHA256 mismatch for {rel}: expected {expected}, got {actual}")


def build_apps_and_launcher(
    root: Path,
    manifest: dict,
    sdk_host: Path,
    cmake: Path,
    out_dir: Path,
    jobs: int,
    launcher_commit: str,
) -> tuple[Path, Path, Path, dict]:
    apps_src = root / "apps"
    launcher_src = root / "launcher"
    apps_build = out_dir / "build-apps-arm"
    launcher_build = out_dir / "build-launcher-arm"
    stage_dir = out_dir / "staging"
    if stage_dir.exists():
        shutil.rmtree(stage_dir)
    stage_dir.mkdir(parents=True)

    toolchain = sdk_host / "share" / "buildroot" / "toolchainfile.cmake"
    targets = list(manifest["apps"])

    run([
        str(cmake), "-S", str(apps_src), "-B", str(apps_build),
        f"-DCMAKE_TOOLCHAIN_FILE={toolchain}",
        "-DCMAKE_BUILD_TYPE=Release",
        "-DBUILD_TESTING=OFF",
    ])
    run([str(cmake), "--build", str(apps_build), "--target", *targets, f"-j{jobs}"])

    # Build launcher directly from the clean launcher Git repo (no prts-*.patch stack!)
    faad_build = apps_build / "applications" / "sonix_music" / "vendor" / "faad2"
    tag = manifest["version"]
    run([
        str(cmake), "-S", str(launcher_src), "-B", str(launcher_build),
        f"-DCMAKE_TOOLCHAIN_FILE={toolchain}",
        "-DCMAKE_BUILD_TYPE=Release",
        f"-DPASSPORT_AUDIO_APP_SOURCE={apps_src / 'applications'}",
        f"-DPASSPORT_FAAD_BUILD={faad_build}",
        f"-DEPASS_OVERRIDE_TAG={tag}",
        f"-DEPASS_OVERRIDE_COMMIT={launcher_commit}",
    ])
    run([str(cmake), "--build", str(launcher_build), "--target", "app_360", "app_720", f"-j{jobs}"])

    app_versions: dict[str, dict] = {}
    for target in targets:
        install_build = apps_build / "applications" / target
        run([str(cmake), "--install", str(install_build), "--strip", "--prefix", str(stage_dir)])

    # Deterministically derive quick_start 180/ shots from single-source 360/ shots
    qs_shots_360 = stage_dir / "quick_start-v2" / "assets" / "shots" / "360"
    qs_shots_180 = stage_dir / "quick_start-v2" / "assets" / "shots" / "180"
    if qs_shots_360.is_dir():
        rc = gen_guide_shots.generate_180(qs_shots_360, qs_shots_180, quality=70)
        if rc != 0:
            raise RuntimeError("Failed to generate quick_start 180/ shots")

    for cfg_path in sorted(stage_dir.glob("*/appconfig.json")):
        cfg = json.loads(cfg_path.read_text(encoding="utf-8"))
        exe_name = cfg["executable"]["file"]
        exe_path = cfg_path.parent / exe_name
        app_versions[cfg_path.parent.name] = {
            "name": cfg.get("name", ""),
            "app_ver": cfg.get("app_ver"),
            "exec": exe_name,
            "sha256": sha256_file(exe_path),
            "size": exe_path.stat().st_size,
        }

    # Build st_lsm6dsx.ko out-of-tree against frozen Linux 5.4.99
    linux = root / manifest["build_host"]["sdk_buildroot"] / "build" / f"linux-{manifest['build_host']['kernel_version']}"
    motion_work = out_dir / "build-motion-kmod"
    if motion_work.exists():
        shutil.rmtree(motion_work)
    motion_work.mkdir(parents=True)
    motion_src = linux / "drivers" / "iio" / "imu" / "st_lsm6dsx"
    for f in ("st_lsm6dsx.h", "st_lsm6dsx_core.c", "st_lsm6dsx_buffer.c", "st_lsm6dsx_shub.c"):
        shutil.copy2(motion_src / f, motion_work / f)
    patch_file = root / "firmware" / "drivers" / "st-lsm6ds3trc-motion.patch"
    with patch_file.open("rb") as pf:
        subprocess.run(["patch", "--directory", str(motion_work), "-p1"], stdin=pf, check=True)
    (motion_work / "Makefile").write_text(
        "obj-m := st_lsm6dsx.o\n"
        "st_lsm6dsx-y := st_lsm6dsx_core.o st_lsm6dsx_buffer.o st_lsm6dsx_shub.o\n",
        encoding="utf-8",
    )
    run([
        "make", "-C", str(linux), f"-j{jobs}", "ARCH=arm",
        f"CROSS_COMPILE={sdk_host / 'bin' / 'arm-linux-'}",
        f"M={motion_work}", "modules",
    ])
    motion_ko = motion_work / "st_lsm6dsx.ko"
    run([str(sdk_host / "bin" / "arm-linux-strip"), "--strip-debug", str(motion_ko)])

    return stage_dir, launcher_build, motion_ko, app_versions


def write_boot_itb(sd_profile: Path, stock: Path, work: Path, out_dir: Path, env: dict[str, str]) -> Path:
    shutil.copy2(stock / "images" / "kernel.its", work / "kernel.its")
    shutil.copy2(stock / "build" / "linux-5.4.99" / "arch" / "arm" / "boot" / "zImage", work / "zImage")
    run(["mkimage", "-f", "kernel.its", "kernel.itb"], cwd=work, env=env)
    trees = (sd_profile / "dtbs.itb").read_bytes()
    code = (work / "kernel.itb").read_bytes()
    for data, limit, label in ((trees, 0x100000, "dtbs.itb"), (code, 0x500000, "kernel.itb")):
        if len(data) > limit:
            raise RuntimeError(f"{label} exceeds {limit} bytes: {len(data)}")
        magic, size = struct.unpack_from(">II", data)
        if magic != 0xD00DFEED or size != len(data):
            raise RuntimeError(f"{label} invalid FIT header")
    boot_itb = out_dir / "boot.itb"
    boot_itb.write_bytes(trees + b"\xff" * (0x100000 - len(trees)) + code)
    return boot_itb


def verify_ubi(path: Path) -> None:
    ubi = path.read_bytes()
    eb = 0x20000
    if len(ubi) % eb != 0 or len(ubi) > 0x1C00000:
        raise RuntimeError(f"rootfs_ubi.img invalid size: {len(ubi)}")
    blocks = [ubi[i:i + eb] for i in range(0, len(ubi), eb)]
    for blk in blocks:
        if blk[:4] != b"UBI#" or blk[2048:2052] != b"UBI!":
            raise RuntimeError("rootfs_ubi.img corrupt UBI header")
        if struct.unpack_from(">II", blk, 16) != (2048, 4096):
            raise RuntimeError("rootfs_ubi.img unexpected UBI offsets")
    if b"rootfs\0" not in blocks[0][4096:4096 + 172]:
        raise RuntimeError("rootfs_ubi.img missing rootfs volume name")


def build_common_and_images(
    root: Path,
    manifest: dict,
    rev: str,
    stage_dir: Path,
    launcher_build: Path,
    motion_ko: Path,
    app_versions: dict,
    apps_sha: str,
    launcher_sha: str,
    dirty: bool,
    include_720_shots: bool,
    build_qemu: bool,
    out_dir: Path,
) -> tuple[Path, Path | None]:
    sdk_root = root / manifest["build_host"]["sdk_buildroot"]
    sdk_host = sdk_root / "host"
    sd_profile = root / manifest["build_host"]["sd_profiles"][rev]
    verify_sha256sums(sd_profile)

    env = os.environ.copy()
    env["PATH"] = f"{sdk_host / 'bin'}:{sdk_host / 'sbin'}:{env.get('PATH', '')}"
    # Support relocated Buildroot host tools whose embedded RPATH still points at the build-time path.
    env["LD_LIBRARY_PATH"] = f"{sdk_host / 'lib'}:{env.get('LD_LIBRARY_PATH', '')}".rstrip(":")

    ts = datetime.now().strftime("%Y%m%d-%H%M%S")
    ver_tag = manifest["version"]
    dirty_suffix = "-dirty" if dirty else ""
    rel_name = f"a3.0-rc2-{rev}-nand-{ver_tag}{dirty_suffix}-{ts}"
    final_fw = out_dir / "firmware" / rel_name
    final_fw.parent.mkdir(parents=True, exist_ok=True)
    qemu_out = out_dir / "qemu" / "qemu-rootfs.ext4"

    # Build launcher binary hashes for release manifest
    strip_bin = sdk_host / "bin" / "arm-linux-strip"
    launcher_info = {}
    with tempfile.TemporaryDirectory(prefix=f"pack-{rev}-", dir=str(out_dir)) as tmp_s:
        work = Path(tmp_s)
        run(["debugfs", "-R", f"dump /rootfs.squashfs {work / 'rootfs.squashfs'}", str(sd_profile / "rootfs.ext4")], env=env)
        assert (work / "rootfs.squashfs").stat().st_size > 0
        shutil.copy2(root / "firmware" / "ubinize-rootfs.cfg", work / "ubinize-rootfs.cfg")

        fw_stage = work / "fw-out"
        fw_stage.mkdir()

        # Prepare manifest JSON content (written into /etc/arkepass-manifest.json and release dir)
        stripped_launchers = {}
        for bin_name in ("app_360", "app_720"):
            dst = work / bin_name
            shutil.copy2(launcher_build / bin_name, dst)
            run([str(strip_bin), "--strip-unneeded", str(dst)], env=env)
            stripped_launchers[bin_name] = dst
            launcher_info[bin_name] = {
                "sha256": sha256_file(dst),
                "size": dst.stat().st_size,
            }

        rel_manifest = {
            "project": manifest["project"],
            "version": ver_tag,
            "board_rev": rev,
            "built_at": datetime.now(timezone.utc).isoformat(),
            "dirty": dirty,
            "repos": {
                "apps": {"commit": apps_sha, "branch": manifest["repos"]["apps"]["branch"]},
                "launcher": {"commit": launcher_sha, "branch": manifest["repos"]["launcher"]["branch"]},
            },
            "include_720_shots": include_720_shots,
            "apps": app_versions,
            "launchers": launcher_info,
            "artifacts": {},
        }
        (work / "arkepass-manifest.json").write_text(
            json.dumps(rel_manifest, indent=2, ensure_ascii=False) + "\n", encoding="utf-8"
        )

        # Assemble rootfs under fakeroot ONCE -> pack NAND UBI -> layer QEMU overlay -> pack QEMU ext4
        fakeroot_script = r"""
set -euo pipefail
work=$1
rev=$2
stage=$3
motion_ko=$4
host=$5
fw_root=$6
include_720=$7
build_qemu=$8
qemu_base=$9
qemu_out=${10}
ver_tag=${11}
launcher_sha=${12}
kver=${13}

cd "$work"
unsquashfs -no-progress -strict-errors -d rootfs rootfs.squashfs
python3 "$fw_root/scripts/patch-preinit-music-v6.py" rootfs/preinit "$stage" --wallpaper-audio
sh -n rootfs/preinit

install -D -m 0644 "$fw_root/rootfs-overlay/NOTICE.md" rootfs/usr/share/doc/arkepass-rev/NOTICE.md
cat > rootfs/etc/os-release << OSREL
NAME=ArkEPass
VERSION=$ver_tag
ID=buildroot
VERSION_ID=2020.02.7
PRETTY_NAME="ArkEPassOS $ver_tag (ArkEPass-Rev $launcher_sha)"
OSREL
install -m 0644 "$work/crengine_license" rootfs/usr/share/doc/arkepass-rev/COPYING.crengine-ng
if [ -f "$work/font_license" ]; then
    install -m 0644 "$work/font_license" rootfs/usr/share/doc/arkepass-rev/COPYING.SourceHanSans
fi
if [ -f "$fw_root/fonts/SourceHanSansSC-Regular.otf" ]; then
    install -D -m 0644 "$fw_root/fonts/SourceHanSansSC-Regular.otf" \
        rootfs/usr/share/fonts/epass/SourceHanSansSC-Regular.otf
    chown 0:0 rootfs/usr/share/fonts/epass/SourceHanSansSC-Regular.otf
    printf 'Installed unified system body font (/usr/share/fonts/epass/SourceHanSansSC-Regular.otf)\n'
fi
if [ -f "$work/launcher_copying" ]; then
    install -m 0644 "$work/launcher_copying" rootfs/usr/share/doc/arkepass-rev/COPYING.launcher
fi
install -m 0644 "$work/arkepass-manifest.json" rootfs/etc/arkepass-manifest.json

install -m 0755 "$fw_root/rootfs-overlay/sdmount" rootfs/usr/sbin/sdmount
install -m 0755 "$host/../build/dosfstools-4.1/src/fsck.fat" rootfs/sbin/fsck.fat
"$host/bin/arm-linux-strip" --strip-unneeded rootfs/sbin/fsck.fat
sed -i "0,/^    remount_sd$/s|^    remount_sd$|    /usr/sbin/sdmount boot > /dev/null 2>\&1|" rootfs/etc/init.d/S01app
grep -Fq "/usr/sbin/sdmount boot" rootfs/etc/init.d/S01app
python3 "$fw_root/scripts/patch-audio-session-supervisor.py" rootfs/etc/init.d/S01app
sh -n rootfs/etc/init.d/S01app
sh -n rootfs/usr/sbin/sdmount
test "$(cat rootfs/etc/passport-revision)" = "$rev"
test -f rootfs/lib/modules/$kver/kernel/sound/soc/codecs/passport-tac5242.ko

# Clean obsolete stock / previous app dirs
for old_dir in rootfs/app/music_player-v* rootfs/app/sonix_music-v* rootfs/app/emulator rootfs/app/emulator-v* \
               rootfs/app/video_player rootfs/app/video_player-v* rootfs/app/ebook_reader rootfs/app/ebook_reader-v* \
               rootfs/app/image_viewer rootfs/app/image_viewer-v* rootfs/app/quick_start rootfs/app/quick_start-v* \
               rootfs/app/imu_cube rootfs/app/imu_cube-v* rootfs/app/recorder rootfs/app/recorder-v* \
               rootfs/app/wallpaper_3d rootfs/app/wallpaper_3d-v*; do
    [ -e "$old_dir" ] && rm -rf -- "$old_dir"
done

# Install all staged apps cleanly (exact same layout on NAND and QEMU!)
for staged in "$stage"/*; do
    [ -d "$staged" ] || continue
    executable=$(python3 -c 'import json,re,sys; app=json.load(open(sys.argv[1])); name=app["executable"]["file"]; assert re.fullmatch(r"(imu_cube|wallpaper_3d|sonix_music|video_player|recorder|ebook_reader|image_viewer|emulator|quick_start)-v[1-9][0-9]*", name) and name.endswith("-v{}".format(app["app_ver"])), name; print(name)' "$staged/appconfig.json")
    application="rootfs/app/$executable"
    cp -a "$staged" "$application"
    case "$executable" in
        quick_start-v*)
            if [ "$include_720" != "1" ] && [ -d "$application/assets/shots/360" ]; then
                rm -rf -- "$application/assets/shots/360"
                printf 'Omitted 720p shots/360 from NAND %s\n' "$executable"
            fi
            ;;
    esac
    chown -R 0:0 "$application"
    case "$executable" in
        sonix_music-v*)
            test ! -e "$application/font.otf"
            test "$(python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))["name"])' "$staged/appconfig.json")" = "音乐播放器"
            ln -sf "/app/$executable/$executable" rootfs/usr/bin/passport-music
            ;;
        quick_start-v*)
            ln -sf "/app/$executable/$executable" rootfs/usr/bin/passport-guide
            sed -i "s|^QUICK_START=.*|QUICK_START=/app/$executable/$executable|" rootfs/etc/init.d/S01app
            grep -Fq "QUICK_START=/app/$executable/$executable" rootfs/etc/init.d/S01app
            ;;
    esac
    printf 'Staged /app/%s\n' "$executable"
done

driver="rootfs/lib/modules/$kver/kernel/drivers/iio/imu/st_lsm6dsx/st_lsm6dsx.ko"
install -m 0644 "$motion_ko" "$driver"
chown 0:0 "$driver"
"$host/sbin/depmod" -a -b rootfs "$kver"
grep -q "st_lsm6dsx_spi.ko:.*st_lsm6dsx.ko" "rootfs/lib/modules/$kver/modules.dep"

for bin in app_360 app_720; do
    install -m 0755 "$work/$bin" "rootfs/root/$bin"
    chown 0:0 "rootfs/root/$bin"
done

# 1. Pack NAND UBIFS
mkfs.ubifs -x lzo -F -m 2048 -e 126976 -c 199 -o rootfs_ubifs.img -r rootfs
ubinize -o fw-out/rootfs_ubi.img -m 2048 -p 131072 -O 2048 -s 2048 ubinize-rootfs.cfg

# 2. Layer QEMU overlay onto the EXACT same rootfs tree -> pristine ext4
if [ "$build_qemu" = "1" ]; then
    cp -a rootfs rootfs-qemu
    # Restore 360/ shots into QEMU rootfs only if requested; default 360p keeps 180/ identical to NAND
    mkdir -p rootfs-qemu/lib/modules/sim rootfs-qemu/etc/init.d rootfs-qemu/usr/sbin
    cp -a "$qemu_base/modules/"*.ko rootfs-qemu/lib/modules/sim/
    install -m 0755 "$qemu_base/overlay/etc/init.d/S00passport-sim" rootfs-qemu/etc/init.d/S00passport-sim
    install -m 0644 "$qemu_base/overlay/etc/inittab" rootfs-qemu/etc/inittab
    install -m 0755 "$qemu_base/overlay/usr/sbin/sdmount" rootfs-qemu/usr/sbin/sdmount
    install -m 0755 "$qemu_base/overlay/usr/sbin/passport-sim-agent" rootfs-qemu/usr/sbin/passport-sim-agent
    # QEMU boots with /dev/vdb (no mmcblk0p1 boot check), so S01app uses sdmount remount.
    # Remove real F1C200s hardware init scripts and ensure /sd & /data mountpoints exist.
    rm -f rootfs-qemu/etc/init.d/S17passport-screen rootfs-qemu/etc/init.d/S18passport-hw
    mkdir -p rootfs-qemu/sd rootfs-qemu/data
    sed -i "s|/usr/sbin/sdmount boot > /dev/null 2>&1|remount_sd|" rootfs-qemu/etc/init.d/S01app
    touch rootfs-qemu/etc/.quick_start_done
    chown -R 0:0 rootfs-qemu/lib/modules/sim rootfs-qemu/etc/init.d/S00passport-sim rootfs-qemu/etc/inittab \
        rootfs-qemu/usr/sbin/sdmount rootfs-qemu/usr/sbin/passport-sim-agent rootfs-qemu/etc/.quick_start_done \
        rootfs-qemu/sd rootfs-qemu/data
    mkdir -p "$(dirname "$qemu_out")"
    rm -f "$qemu_out.tmp"
    mke2fs -q -t ext4 -d rootfs-qemu -b 4096 -L passport-sim "$qemu_out.tmp" 160M
    e2fsck -fn "$qemu_out.tmp"
    mv -f "$qemu_out.tmp" "$qemu_out"
    printf 'Packed QEMU rootfs: %s\n' "$qemu_out"
fi
"""
        shutil.copy2(
            root / "apps" / "applications" / "ebook_reader" / "vendor" / "crengine-ng" / "LICENSE",
            work / "crengine_license",
        )
        font_lic = root / "apps" / "applications" / "sonix_music" / "LICENSE.font"
        if font_lic.is_file():
            shutil.copy2(font_lic, work / "font_license")
        copying = root / "launcher" / "COPYING"
        if copying.is_file():
            shutil.copy2(copying, work / "launcher_copying")

        qemu_base = root / "qemu-base"
        run([
            "fakeroot", "--", "bash", "-c", fakeroot_script, "_",
            str(work), rev, str(stage_dir), str(motion_ko), str(sdk_host),
            str(root / "firmware"),
            "1" if include_720_shots else "0",
            "1" if build_qemu else "0",
            str(qemu_base),
            str(qemu_out),
            ver_tag,
            launcher_sha,
            manifest["build_host"]["kernel_version"],
        ], env=env)

        boot_itb = write_boot_itb(sd_profile, sdk_root, work, fw_stage, env)
        ubi_img = fw_stage / "rootfs_ubi.img"
        verify_ubi(ubi_img)

        rel_manifest["artifacts"] = {
            "boot.itb": {"sha256": sha256_file(boot_itb), "size": boot_itb.stat().st_size},
            "rootfs_ubi.img": {"sha256": sha256_file(ubi_img), "size": ubi_img.stat().st_size},
        }
        if build_qemu and qemu_out.is_file():
            rel_manifest["artifacts"]["qemu-rootfs.ext4"] = {
                "sha256": sha256_file(qemu_out),
                "size": qemu_out.stat().st_size,
            }
        (fw_stage / "release-manifest.json").write_text(
            json.dumps(rel_manifest, indent=2, ensure_ascii=False) + "\n", encoding="utf-8"
        )
        sums_lines = [
            f"{sha256_file(boot_itb)}  boot.itb",
            f"{sha256_file(ubi_img)}  rootfs_ubi.img",
            f"{sha256_file(fw_stage / 'release-manifest.json')}  release-manifest.json",
        ]
        (fw_stage / "SHA256SUMS").write_text("\n".join(sums_lines) + "\n", encoding="utf-8")
        verify_sha256sums(fw_stage)
        shutil.move(str(fw_stage), str(final_fw))

    print(f"[OK] NAND release ready: {final_fw}")
    if build_qemu and qemu_out.is_file():
        print(f"[OK] QEMU rootfs ready:  {qemu_out}")
    return final_fw, (qemu_out if build_qemu else None)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[1])
    ap.add_argument("--rev", choices=("rev1", "rev2"), default="rev1")
    ap.add_argument("--apps-sha", required=True)
    ap.add_argument("--launcher-sha", required=True)
    ap.add_argument("--dirty", action="store_true")
    ap.add_argument("--jobs", type=int, default=os.cpu_count() or 16)
    ap.add_argument("--include-720-shots", action="store_true")
    ap.add_argument("--no-qemu", action="store_true")
    args = ap.parse_args()

    root = args.root.resolve()
    manifest = json.loads((root / "manifest.json").read_text(encoding="utf-8"))
    sdk_host = root / manifest["build_host"]["sdk_buildroot"] / "host"
    cmake = root / manifest["build_host"]["sdk_cmake"]
    out_dir = root / "out"
    out_dir.mkdir(parents=True, exist_ok=True)

    # Gate: run guide shot lint on remote before compiling
    rc = gen_guide_shots.lint_guide(root / "apps")
    if rc != 0:
        return rc

    stage_dir, launcher_build, motion_ko, app_versions = build_apps_and_launcher(
        root, manifest, sdk_host, cmake, out_dir, args.jobs, args.launcher_sha
    )
    build_common_and_images(
        root=root,
        manifest=manifest,
        rev=args.rev,
        stage_dir=stage_dir,
        launcher_build=launcher_build,
        motion_ko=motion_ko,
        app_versions=app_versions,
        apps_sha=args.apps_sha,
        launcher_sha=args.launcher_sha,
        dirty=args.dirty,
        include_720_shots=args.include_720_shots,
        build_qemu=not args.no_qemu,
        out_dir=out_dir,
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
