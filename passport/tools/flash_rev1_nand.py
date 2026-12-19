"""Update rev1 boot and rootfs on a board already running RC2 U-Boot.

FLASHING WINDOW & WAIT CONVENTION (MANDATORY FOR AGENTS / AUTOMATION):
  1. Never run actual NAND flashing headless or fire-and-forget.
  2. Always show a visible foreground console window and wait for completion:
       - This script auto-spawns a visible Windows console (CREATE_NEW_CONSOLE +
         SW_SHOWNORMAL) and calls .wait() whenever launched without a console
         window (unless --verify-only or --no-window is passed).
       - From PowerShell, pass clean arguments via -Wait:
         Start-Process -Wait -PassThru -WindowStyle Normal -FilePath python `
           -ArgumentList 'tools/epass_flasher_V2/flash_rev1_nand.py', `
                         '--release', 'releases/custom/a3.0-rc2-rev1-nand', `
                         '--log', 'passport-nand-flash.log'
  3. Always verify the exit code and '--log' tail ('SUCCESS:') after wait().
"""

import argparse
import ctypes
import hashlib
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile
from threading import Timer
import time

from flash_rc2_nand import DFU, DFU_ID, FILES, IMAGES, TOOLS, XFEL, check_fel, wait_for_dfu


NAND_RELEASE = TOOLS.parents[1] / "releases/custom/a3.0-rc2-rev1-nand"
PARTITIONS = {"boot": "boot.itb", "rootfs": "rootfs_ubi.img"}
PARTITION_BYTES = {"boot": 0x600000, "rootfs": 0x1C00000}
NAND_UBOOT_SIZE = 457264
ENVIRONMENT = b"device_rev=0.6\nscreen=hsd\n"
DFU_PROGRESS = re.compile(r"^(Upload|Download)\s+\[[^\]]*\]\s*(\d+)%\s+(\d+)\s+bytes$")
XFEL_PROGRESS = re.compile(r"^\s*(\d+)%\s+\[[^\]]*\].*$")


def sha256(path):
    with path.open("rb") as data:
        return hashlib.file_digest(data, "sha256").hexdigest()


def check_package(release):
    hashes = {}
    for line in (release / "SHA256SUMS").read_text().splitlines():
        digest, name = line.split("  ", 1)
        if not re.fullmatch("[0-9a-f]{64}", digest):
            raise RuntimeError("Invalid firmware checksum")
        hashes[name] = digest
    if hashes.keys() != set(PARTITIONS.values()):
        raise RuntimeError("Unexpected NAND package members")
    for name, expected in hashes.items():
        if sha256(release / name) != expected:
            raise RuntimeError(f"Checksum mismatch: {name}")
    if sha256(IMAGES / "u-boot.bin") != FILES["u-boot.bin"]:
        raise RuntimeError("RC2 RAM U-Boot checksum mismatch")
    with (release / PARTITIONS["boot"]).open("rb") as boot:
        if boot.read(4) != b"\xd0\x0d\xfe\xed":
            raise RuntimeError("Invalid device-tree FIT header")
        boot.seek(0x100000)
        if boot.read(4) != b"\xd0\x0d\xfe\xed":
            raise RuntimeError("Invalid kernel FIT header")
    rootfs = release / PARTITIONS["rootfs"]
    with rootfs.open("rb") as image:
        if image.read(4) != b"UBI#" or rootfs.stat().st_size > PARTITION_BYTES["rootfs"]:
            raise RuntimeError("Invalid NAND rootfs UBI image")


def timestamp(log, message):
    line = f"[{time.strftime('%H:%M:%S')}] {message}"
    print(line, flush=True)
    log.write(line + "\n")
    log.flush()


def run_live(log, *args, timeout, upload_bytes=None):
    command = [str(arg) for arg in args]
    interactive = sys.stdout.isatty()
    progress_width = 0
    transferred = None
    with subprocess.Popen(
        command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
        text=True, errors="replace",
    ) as child:
        timer = Timer(timeout, child.kill)
        timer.daemon = True
        timer.start()
        try:
            lines = []
            for raw in child.stdout:
                line = raw.rstrip()
                if not line:
                    continue
                progress = DFU_PROGRESS.fullmatch(line)
                if progress:
                    direction, reported, count = progress.groups()
                    transferred = int(count)
                    expected = upload_bytes if direction == "Upload" else None
                    if interactive:
                        percent = min(100, transferred * 100 // expected) if expected else int(reported)
                        suffix = f" / {expected:,}" if expected else ""
                        display = f"{direction} {percent:3d}%   {transferred:,}{suffix} bytes"
                        print("\r" + display.ljust(progress_width), end="", flush=True)
                        progress_width = max(progress_width, len(display))
                    continue
                xfel = XFEL_PROGRESS.fullmatch(line)
                if xfel:
                    pct = int(xfel.group(1))
                    display = line.lstrip()
                    if interactive:
                        print("\r" + display.ljust(progress_width), end="", flush=True)
                        progress_width = max(progress_width, len(display))
                    if pct >= 100:
                        if interactive:
                            print(flush=True)
                            progress_width = 0
                        else:
                            print(display, flush=True)
                        log.write(display + "\n")
                        log.flush()
                    continue
                if progress_width:
                    if line == "Upload done." and transferred is not None:
                        display = f"Upload complete   {transferred:,} bytes"
                        print("\r" + display.ljust(progress_width), end="")
                    print(flush=True)
                    progress_width = 0
                print(line, flush=True)
                log.write(line + "\n")
                log.flush()
                lines.append(line)
            rc = child.wait()
        finally:
            timer.cancel()
            if progress_width:
                print(flush=True)
    error = re.compile(r"failed to|(?:^|\s)error:", re.IGNORECASE)
    if rc or any(error.search(line) for line in lines):
        raise RuntimeError(f"Command stopped: {Path(command[0]).name} {command[1]} (exit {rc})")
    return lines


def verify_and_reboot(log, release, temp):
    for partition, name in PARTITIONS.items():
        timestamp(log, f"Reading back the written {partition} image")
        path = wait_for_dfu()
        image = release / name
        readback = temp / f"{partition}-readback.bin"
        # Upload ends at the partition boundary. Compare the programmed prefix
        # and allow for unused space and NAND bad blocks beyond the image.
        run_live(log, DFU, "-d", DFU_ID, "-p", path, "-a", partition,
                 "-U", readback, timeout=300, upload_bytes=PARTITION_BYTES[partition])
        with readback.open("rb") as actual, image.open("rb") as expected:
            while chunk := expected.read(65536):
                if actual.read(len(chunk)) != chunk:
                    raise RuntimeError(f"{partition} image readback does not match")
        timestamp(log, f"{partition} image readback matches ({image.stat().st_size} bytes)")

    reboot(log, verified=True)


def reboot(log, *, verified):
    path = wait_for_dfu()
    timestamp(log, "Detaching DFU to boot the updated board")
    run_live(log, DFU, "-d", DFU_ID, "-p", path, "-a", "rootfs", "-e", timeout=25)
    if verified:
        timestamp(log, "SUCCESS: boot and rootfs transfers and readbacks verified")
    else:
        timestamp(log, "SUCCESS: boot and rootfs transfers confirmed, readback skipped")


def flash(log, release, erase_data=False, *, readback=False):
    check_package(release)
    timestamp(log, "Firmware hashes and NAND headers verified")
    check_fel()
    with tempfile.TemporaryDirectory(prefix="passport-rev1-nand-") as temp:
        temp = Path(temp)
        uboot = temp / "installed-uboot.bin"
        bootenv = temp / "installed-bootenv.bin"
        timestamp(log, "Reading existing NAND U-Boot and boot settings")
        run_live(log, XFEL, "spinand", "read", "0", NAND_UBOOT_SIZE, uboot, timeout=45)
        if sha256(uboot) != FILES["u-boot-sunxi-with-nand-spl.bin"]:
            raise RuntimeError("Board U-Boot differs from the expected official RC2 binary")
        run_live(log, XFEL, "spinand", "read", "0xE0000", "0x6000", bootenv, timeout=15)
        current = bootenv.read_bytes().split(b"\x00", 1)[0].split(b"\xff", 1)[0]
        settings = dict(line.split(b"=", 1) for line in current.splitlines() if b"=" in line)
        if settings != {b"device_rev": b"0.6", b"screen": b"hsd"}:
            raise RuntimeError("Board boot settings differ from the expected RC2 v0.6 HSD configuration")

        # RC2 mailbox type 1 selects NAND; flags 1 clears its data partition (OverlayFS), 0 preserves it.
        env = ENVIRONMENT + b"\x00"
        mailbox = temp / "bootinfo.bin"
        flag = 1 if erase_data else 0
        mailbox.write_bytes(b"Mostima_" + bytes((1, flag, 0, 0)) + struct.pack("<I", len(env)) + env)
        timestamp(log, f"Entering RC2 NAND DFU with data-erase flag {'on' if erase_data else 'off'}")
        run_live(log, XFEL, "ddr", timeout=25)
        run_live(log, XFEL, "write", "0x80000000", mailbox, timeout=15)
        run_live(log, XFEL, "write", "0x81700000", IMAGES / "u-boot.bin", timeout=45)
        run_live(log, XFEL, "exec", "0x81700000", timeout=15)

        for part, name in PARTITIONS.items():
            path = wait_for_dfu()
            timestamp(log, f"Writing NAND {part}: {name}")
            output = run_live(log, DFU, "-d", DFU_ID, "-p", path, "-a", part,
                              "-D", release / name, timeout=300)
            if not any("download done" in line.lower() for line in output):
                raise RuntimeError(f"DFU did not confirm completion of {part}")

        if readback:
            verify_and_reboot(log, release, temp)
        else:
            reboot(log, verified=False)


def resume_verification(log, release, previous_log):
    check_package(release)
    previous = previous_log.read_text(encoding="utf-8").lower()
    _, sep, part_log = previous.partition("writing nand boot:")
    boot, root_sep, rootfs = part_log.partition("writing nand rootfs:")
    if not sep or not root_sep or "download done" not in boot or "download done" not in rootfs:
        raise RuntimeError("The previous log does not confirm both transfers")
    timestamp(log, "Resuming verification without writing either partition")
    with tempfile.TemporaryDirectory(prefix="passport-rev1-readback-") as temp:
        verify_and_reboot(log, release, Path(temp))


def has_console_window():
    if os.name != "nt":
        return True
    try:
        return bool(ctypes.windll.kernel32.GetConsoleWindow())
    except OSError:
        return True


def relaunch_in_visible_window(log_path):
    """Spawn a visible foreground console running this script and wait for exit."""
    args = [
        sys.executable,
        str(Path(__file__).resolve()),
        *(a for a in sys.argv[1:] if a != "--window"),
        "--in-window",
    ]
    si = subprocess.STARTUPINFO()
    si.dwFlags |= subprocess.STARTF_USESHOWWINDOW
    si.wShowWindow = 1  # SW_SHOWNORMAL
    proc = subprocess.Popen(
        args,
        cwd=str(Path.cwd()),
        startupinfo=si,
        creationflags=subprocess.CREATE_NEW_CONSOLE,
    )
    rc = proc.wait()
    if log_path.is_file():
        print(log_path.read_text(encoding="utf-8", errors="replace"), end="", flush=True)
    return rc


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--log", type=Path, required=True)
    parser.add_argument("--release", type=Path, default=NAND_RELEASE)
    parser.add_argument("--erase-data", action="store_true")
    parser.add_argument("--window", action="store_true",
                        help="Force running inside a visible foreground console window and wait")
    parser.add_argument("--no-window", action="store_true",
                        help="Disable auto visible-console relaunch when invoked without a console")
    parser.add_argument("--in-window", action="store_true", help=argparse.SUPPRESS)
    modes = parser.add_mutually_exclusive_group()
    modes.add_argument("--readback", action="store_true",
                       help="Compare boot and rootfs after writing, before reboot (default: skip)")
    modes.add_argument("--verify-only", action="store_true",
                       help="Verify local package without accessing the device")
    modes.add_argument("--resume-verification", type=Path, metavar="PREVIOUS_LOG")
    args = parser.parse_args()
    if args.resume_verification and args.resume_verification.resolve() == args.log.resolve():
        parser.error("--log must differ from --resume-verification")
    need_window = (
        os.name == "nt"
        and not args.in_window
        and not args.no_window
        and (args.window or (not args.verify_only and not has_console_window()))
    )
    if need_window:
        return relaunch_in_visible_window(args.log)
    if os.name == "nt" and args.in_window:
        try:
            ctypes.windll.kernel32.SetConsoleTitleW("ePass rev1 SPI-NAND Flasher")
        except OSError:
            pass
    rc = 0
    with args.log.open("w", encoding="utf-8") as log:
        try:
            if args.verify_only:
                check_package(args.release)
                timestamp(log, "NAND package verified")
            elif args.resume_verification:
                resume_verification(log, args.release, args.resume_verification)
            else:
                flash(log, args.release, erase_data=args.erase_data, readback=args.readback)
        except (OSError, RuntimeError, subprocess.SubprocessError, KeyboardInterrupt) as error:
            timestamp(log, f"STOPPED: {error}")
            rc = 1
    if os.name == "nt" and args.in_window:
        time.sleep(3 if rc == 0 else 5)
    return rc


if __name__ == "__main__":
    raise SystemExit(main())
