#!/usr/bin/env python3
"""Automated QEMU screenshot workflow for quick_start-v2 guide assets.

Drives real passport_sim_capture.exe (H.264 stateless VDEC, silent ALSA drain,
50 Hz angle-conserving IMU, virtio-serial evdev keys, ttyAMA0 console), validates
captured frames, generates labeled contact_sheet.png, and exports baseline JPEG
(q=70) assets in 180x320 and 360x640.
"""
from __future__ import annotations

import argparse
import hashlib
import os
import subprocess
import sys
import time
from pathlib import Path
from typing import List, Tuple

from PIL import Image, ImageDraw, ImageStat

REPO_ROOT = Path(__file__).resolve().parents[1]
DEFAULT_RUNNER = REPO_ROOT / "out" / "sim" / "Release" / "passport_sim_capture.exe"
DEFAULT_QEMU = REPO_ROOT / "tools" / "passport_sim" / "runtime" / "qemu" / "qemu-system-arm.exe"
DEFAULT_ZIMAGE = REPO_ROOT / "out" / "qemu" / "zImage"
DEFAULT_ROOTFS = REPO_ROOT / "out" / "qemu" / "qemu-rootfs.ext4"
DEFAULT_SD_IMG = REPO_ROOT / "out" / "qemu" / "sim_sd.img"
DEFAULT_WORK = REPO_ROOT / "out" / "shots"
DEFAULT_OUT = REPO_ROOT / "apps" / "applications" / "quick_start" / "assets" / "shots"

SHOT_ORDER: List[Tuple[str, bool]] = [
    # (shot_name, export_to_guide_assets)
    ("playback", True),
    ("mainmenu", True),
    ("oplist", True),
    ("applist", True),
    ("settings", True),
    ("sysinfo", True),
    ("sonix_music", True),
    ("sonix_playing", True),
    ("video_player", True),
    ("recorder", True),
    ("ebook_reader", True),
    ("ebook_bars", True),
    ("image_viewer", True),
    ("image_cursor", True),
    ("emulator_roms", True),
    ("emulator_play", True),
    ("emulator_menu", True),
    ("imu_cube", True),
    ("wallpaper_3d", True),
    ("quick_start_home", True),
    ("quick_start_apps", True),
]


def build_script(raw_dir: Path) -> str:
    def p(name: str) -> str:
        return str((raw_dir / f"{name}.ppm").resolve()).replace("\\", "/")

    return f"""# Auto-generated QEMU screenshot workflow (real VDEC/ALSA/IMU/uinput payloads)
wait_boot 40000
wait_vdec 12 20000
wait_nonblack 10 15000
wait_ms 800
shot {p("playback")}

# Real physical key navigation in app_360
# Main menu (KEY_4 from playback)
key_wait 4 90 4000 500
wait_ms 400
shot {p("mainmenu")}

# Back to playback -> KEY_1 opens operator list (oplist)
key_wait 4 90 4000 500
wait_ms 250
key_wait 1 90 4000 500
wait_ms 350
shot {p("oplist")}

# Back to playback -> mainmenu (focus resets to 0=干员) -> 应用 (2x KEY_2, KEY_3)
key_wait 4 90 4000 500
key_wait 4 90 4000 500
key 2 80 220
key 2 80 220
key_wait 3 90 4000 500
wait_ms 400
shot {p("applist")}

# Back to mainmenu (focus resets to 0=干员) -> 设置 (4x KEY_2, KEY_3)
key_wait 4 90 4000 500
key 2 80 220
key 2 80 220
key 2 80 220
key 2 80 220
key_wait 3 90 4000 500
wait_ms 400
shot {p("settings")}

# Back to mainmenu (focus resets to 0=干员) -> 设备 (5x KEY_2, KEY_3)
key_wait 4 90 4000 500
key 2 80 220
key 2 80 220
key 2 80 220
key 2 80 220
key 2 80 220
key_wait 3 90 4000 500
wait_ms 400
shot {p("sysinfo")}

# Stop app_360 supervisor cleanly to launch each built-in app directly on DRM master
wait_serial usb_aio 20000
wait_ms 800
serial /etc/init.d/S01app stop; sleep 1; killall -9 app_360 2>/dev/null || true; sleep 1; echo APP""STOPPED
wait_serial APPSTOPPED 12000

# 1. sonix_music (home + playing)
serial /app/sonix_music-v23/sonix_music-v23 >/tmp/cap_sonix.log 2>&1 &
wait_ms 4500
wait_stable 500 5000
shot {p("sonix_music")}
key_wait 3 90 4000 500
wait_ms 600
key_wait 3 90 4000 500
wait_ms 2500
shot {p("sonix_playing")}
serial killall sonix_music-v23 2>/dev/null || true; sleep 1; echo NEXT""APP1
wait_serial NEXTAPP1 8000

# 2. video_player (real H.264 V4L2 Request API + SRT subtitle)
serial /app/video_player-v13/video_player-v13 /sd/video/furina-piano-demo.mp4 >/tmp/cap_vid.log 2>&1 &
wait_ms 5000
wait_nonblack 12 10000
wait_ms 2500
shot {p("video_player")}
serial killall video_player-v13 2>/dev/null || true; sleep 1; cat /tmp/cap_vid.log; echo NEXT""APP2
wait_serial NEXTAPP2 8000

# 3. recorder
serial /app/recorder-v19/recorder-v19 >/tmp/cap_rec.log 2>&1 &
wait_ms 3000
wait_stable 500 4000
shot {p("recorder")}
serial killall recorder-v19 2>/dev/null || true; sleep 1; echo NEXT""APP3
wait_serial NEXTAPP3 8000

# 4. ebook_reader (borderless reading + dual bar popup)
serial /app/ebook_reader-v2/ebook_reader-v2 /sd/ebook/sample_book.epub >/tmp/cap_eb.log 2>&1 &
wait_ms 7000
wait_stable 600 10000
shot {p("ebook_reader")}
key_wait 3 90 3000 400
wait_ms 400
shot {p("ebook_bars")}
serial killall ebook_reader-v2 2>/dev/null || true; sleep 1; cat /tmp/cap_eb.log; echo NEXT""APP4
wait_serial NEXTAPP4 8000

# 5. image_viewer (Fit at real %)
imu_reset
serial /app/image_viewer-v2/image_viewer-v2 /sd/pictures/illust_140976027_20260224_132857.png >/tmp/cap_iv.log 2>&1 &
wait_ms 4500
wait_stable 500 5000
shot {p("image_viewer")}
serial killall image_viewer-v2 2>/dev/null || true; sleep 1; echo NEXT""APP5
wait_serial NEXTAPP5 8000

# 6. image_viewer cursor box-zoom overlay (hold KEY_1 while tilting IMU diagonally)
imu_reset
serial /app/image_viewer-v2/image_viewer-v2 /sd/pictures/20260405_015904.jpg >/tmp/cap_iv2.log 2>&1 &
wait_ms 4500
wait_stable 500 5000
key_wait 3 90 3000 400
wait_ms 600
key_down 1 200
imu 14 14 0
wait_ms 900
shot {p("image_cursor")}
key_up 1 100
imu_reset
serial killall image_viewer-v2 2>/dev/null || true; sleep 1; echo NEXT""APP6
wait_serial NEXTAPP6 8000

# 7. emulator (ROM list -> playing -> pause menu with HELP GUIDE)
serial /app/emulator/emulator-v3 >/tmp/cap_emu.log 2>&1 &
wait_ms 2500
wait_stable 400 4000
key_wait 3 90 3000 400
wait_ms 300
shot {p("emulator_roms")}
key_wait 3 90 4000 500
wait_ms 1800
shot {p("emulator_play")}
key_wait 4 90 3000 400
wait_ms 300
shot {p("emulator_menu")}
serial killall emulator-v3 2>/dev/null || true; sleep 1; echo NEXT""APP7
wait_serial NEXTAPP7 8000

# 8. imu_cube (angled 3D cube driven by real 50Hz IMU stream)
imu_reset
serial /app/imu_cube/imu_cube-v11 >/tmp/cap_imu.log 2>&1 &
wait_ms 2200
key 3 80 300
imu 22 -18 8
wait_ms 1200
shot {p("imu_cube")}
imu_reset
serial killall imu_cube-v11 2>/dev/null || true; sleep 1; echo NEXT""APP8
wait_serial NEXTAPP8 8000

# 9. wallpaper_3d (library view with 41x41 3D parallax wallpapers)
serial /app/wallpaper_3d-v7/wallpaper_3d-v7 >/tmp/cap_wp.log 2>&1 &
wait_ms 3000
wait_stable 500 5000
shot {p("wallpaper_3d")}
serial killall wallpaper_3d-v7 2>/dev/null || true; sleep 1; echo NEXT""APP9
wait_serial NEXTAPP9 8000

# 10. quick_start-v2 home menu + apps submenu
serial /app/quick_start-v2/quick_start-v2 >/tmp/cap_qs.log 2>&1 &
wait_ms 2500
wait_stable 500 4000
shot {p("quick_start_home")}
key 2 80 200
key 2 80 200
key_wait 3 90 3000 400
wait_ms 300
shot {p("quick_start_apps")}
serial killall quick_start-v2 2>/dev/null || true; sleep 1; echo CAP""ALLDONE
wait_serial CAPALLDONE 8000

poweroff
"""


def make_contact_sheet(raw_dir: Path, out_png: Path) -> List[str]:
    issues: List[str] = []
    items: List[Tuple[str, Image.Image, float]] = []
    hashes = {}
    for name, _ in SHOT_ORDER:
        ppm = raw_dir / f"{name}.ppm"
        if not ppm.exists():
            issues.append(f"MISSING: {name}")
            continue
        im = Image.open(ppm).convert("RGB")
        lum = sum(ImageStat.Stat(im).mean) / 3.0
        h = hashlib.md5(im.tobytes()).hexdigest()
        if lum < 4.0:
            issues.append(f"DARK({lum:.1f}): {name}")
        if h in hashes:
            issues.append(f"DUPLICATE of {hashes[h]}: {name}")
        else:
            hashes[h] = name
        items.append((name, im, lum))

    if not items:
        return issues
    cols = 5
    rows = (len(items) + cols - 1) // cols
    tw, th = 180, 320
    pad = 10
    lbl_h = 24
    sheet = Image.new("RGB", (cols * (tw + pad) + pad, rows * (th + lbl_h + pad) + pad), (18, 22, 28))
    draw = ImageDraw.Draw(sheet)
    for idx, (name, im, lum) in enumerate(items):
        r, c = divmod(idx, cols)
        x = pad + c * (tw + pad)
        y = pad + r * (th + lbl_h + pad)
        sheet.paste(im.resize((tw, th), Image.LANCZOS), (x, y))
        draw.text((x + 4, y + th + 4), f"{name} (L{lum:.0f})", fill=(210, 225, 240))
    sheet.save(out_png)
    return issues


def export_jpegs(raw_dir: Path, out_dir: Path) -> int:
    """Export single-source 360x640 JPEGs only; 180/ is derived at build/staging time."""
    count = 0
    (out_dir / "360").mkdir(parents=True, exist_ok=True)
    for name, export in SHOT_ORDER:
        if not export:
            continue
        ppm = raw_dir / f"{name}.ppm"
        if not ppm.exists():
            continue
        im = Image.open(ppm).convert("RGB")
        dst = out_dir / "360" / f"{name}.jpg"
        im.resize((360, 640), Image.LANCZOS).save(dst, quality=70, optimize=True)
        count += 1
    return count


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--runner", type=Path, default=DEFAULT_RUNNER)
    ap.add_argument("--qemu", type=Path, default=DEFAULT_QEMU)
    ap.add_argument("--zimage", type=Path, default=DEFAULT_ZIMAGE)
    ap.add_argument("--rootfs", type=Path, default=DEFAULT_ROOTFS)
    ap.add_argument("--sd-img", type=Path, default=DEFAULT_SD_IMG)
    ap.add_argument("--work-dir", type=Path, default=DEFAULT_WORK)
    ap.add_argument("--out-dir", type=Path, default=DEFAULT_OUT)
    ap.add_argument("--base-port", type=int, default=18700)
    ap.add_argument("--export", action="store_true", help="Export JPEG assets into quick_start/assets/shots/")
    ap.add_argument("--skip-capture", action="store_true", help="Only rebuild contact sheet / export from existing PPMs")
    args = ap.parse_args()

    args.work_dir.mkdir(parents=True, exist_ok=True)
    script_file = args.work_dir / "capture.script"

    if not args.skip_capture:
        script_file.write_text(build_script(args.work_dir), encoding="utf-8")
        cmd = [
            str(args.runner),
            "--qemu", str(args.qemu),
            "--zimage", str(args.zimage),
            "--rootfs", str(args.rootfs),
            "--sd-img", str(args.sd_img),
            "--script", str(script_file),
            "--base-port", str(args.base_port),
        ]
        print("Running:", " ".join(cmd))
        t0 = time.time()
        res = subprocess.run(cmd)
        print(f"Capture finished in {time.time() - t0:.1f}s rc={res.returncode}")
        if res.returncode != 0:
            return res.returncode

    sheet_path = args.work_dir / "contact_sheet.png"
    issues = make_contact_sheet(args.work_dir, sheet_path)
    print(f"Contact sheet: {sheet_path}")
    if issues:
        print("ISSUES:")
        for line in issues:
            print(" ", line)
    else:
        print("All shots passed non-dark & uniqueness checks!")

    if args.export:
        n = export_jpegs(args.work_dir, args.out_dir)
        print(f"Exported {n} shots x2 resolutions to {args.out_dir}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
