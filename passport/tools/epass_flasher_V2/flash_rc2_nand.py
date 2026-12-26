"""Flash the official a3.0-rc2 SPI-NAND images for ePass v0.6 / HSD."""

import argparse
import hashlib
from pathlib import Path
import re
import struct
import subprocess
import tempfile
import time


TOOLS = Path(__file__).resolve().parent
IMAGES = TOOLS.parents[1] / "releases" / "buildroot" / "a3.0-rc2"
XFEL = TOOLS / "bin" / "xfel.exe"
DFU = TOOLS / "bin" / "dfu-util.exe"
DFU_ID = "1f3a:1010"
FILES = {
    "u-boot.bin": "0935833528c35eed3ed16d883903fdd998379d95ddcaefa4697ca3c53831dd99",
    "u-boot-sunxi-with-nand-spl.bin": "07317e0fc18ae6deda6bfcc78cb4c123ed234d359c254403b1e412b10547f25d",
    "boot.itb": "b22f1772edb61f3fbf91ad5829e3a2bea1ce665cb0f90fe2fc1662950c176587",
    "rootfs_ubi.img": "52fbcfdeada493c7c2157b1a7a1a8e1860e77ecab475a5b4577a2bd9776c99d3",
}
PARTITIONS = {
    "uboot": "u-boot-sunxi-with-nand-spl.bin",
    "boot": "boot.itb",
    "rootfs": "rootfs_ubi.img",
}


def run(*args, timeout=30, capture=False):
    return subprocess.run(
        [str(arg) for arg in args],
        check=True,
        timeout=timeout,
        capture_output=capture,
        text=capture,
    ).stdout


def check_files():
    for name, expected in FILES.items():
        with (IMAGES / name).open("rb") as image:
            actual = hashlib.file_digest(image, "sha256").hexdigest()
        if actual != expected:
            raise RuntimeError(f"Firmware SHA-256 mismatch: {name}")
        print(f"Verified {name}", flush=True)
    for path in (XFEL, DFU, TOOLS / "bin" / "libusb-1.0.dll"):
        if not path.is_file():
            raise FileNotFoundError(path)


def check_fel():
    query = (
        "Get-PnpDevice -PresentOnly | Where-Object "
        r"InstanceId -Match '^USB\\VID_1F3A&PID_(EFE8|1010)\\' "
        "| Select-Object -ExpandProperty InstanceId"
    )
    devices = run("powershell.exe", "-NoProfile", "-Command", query, capture=True).splitlines()
    if len(devices) != 1 or "PID_EFE8" not in devices[0].upper():
        raise RuntimeError("Connect exactly one target board in FEL mode and disconnect the seller's board.")
    version = run(XFEL, "version", capture=True)
    if "0x00166300" not in version.lower():
        raise RuntimeError(f"Expected F1C100S/F1C200S/F1C500S FEL device. Output: {version.strip()}")
    print(version.strip())
    nand = run(XFEL, "spinand", capture=True)
    if "found spi nand flash" not in nand.lower():
        raise RuntimeError(f"SPI NAND could not be identified. Output: {nand.strip()}")
    print(nand.strip())


def boot_mailbox():
    payload = b"device_rev=0.6\nscreen=hsd\n\x00"
    # Official mailbox: boot type 1 selects NAND, flag 1 clears the old data area.
    return b"Mostima_" + bytes((1, 1, 0, 0)) + struct.pack("<I", len(payload)) + payload


def wait_for_dfu(seconds=60):
    deadline = time.monotonic() + seconds
    last_output = ""
    while time.monotonic() < deadline:
        try:
            output = run(DFU, "-d", DFU_ID, "-l", timeout=5, capture=True)
        except subprocess.TimeoutExpired:
            # Retry enumeration only. Never retry a partition write automatically.
            last_output = "dfu-util device enumeration timed out"
            continue
        devices = {}
        for line in output.splitlines():
            if f"found dfu: [{DFU_ID}]" not in line.lower():
                continue
            path = re.search(r'path="([^"]+)"', line)
            alt = re.search(r'name="([^"]+)"', line)
            if path and alt:
                devices.setdefault(path[1], set()).add(alt[1])
        if len(devices) > 1:
            raise RuntimeError("More than one Allwinner DFU device is attached.")
        if devices:
            path, alts = next(iter(devices.items()))
            if set(PARTITIONS) <= alts:
                return path
        last_output = output
        time.sleep(0.5)
    raise RuntimeError(f"SPI-NAND DFU endpoints did not become ready. Last listing:\n{last_output}")


def flash():
    with tempfile.TemporaryDirectory(prefix="epass-rc2-") as directory:
        mailbox = Path(directory) / "bootinfo.bin"
        mailbox.write_bytes(boot_mailbox())
        run(XFEL, "ddr")
        run(XFEL, "write", "0x80000000", mailbox)
        run(XFEL, "write", "0x81700000", IMAGES / "u-boot.bin")
        run(XFEL, "exec", "0x81700000")

    for partition, filename in PARTITIONS.items():
        print(f"Waiting for DFU, then writing {partition} ({filename})...", flush=True)
        path = wait_for_dfu()
        run(DFU, "-d", DFU_ID, "-p", path, "-a", partition, "-D", IMAGES / filename, timeout=300)
        time.sleep(2)

    print("All three images transferred. Requesting DFU detach.", flush=True)
    path = wait_for_dfu()
    run(DFU, "-d", DFU_ID, "-p", path, "-a", "rootfs", "-e")
    print("Complete. Allow the board to reboot.", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", help="Verify local files only.")
    args = parser.parse_args()
    check_files()
    if args.check:
        return 0
    print("\na3.0-rc2 / v0.6 / HSD (360x640) / onboard SPI NAND")
    print("This migrates from a2.7.0 and erases the board's NAND data. Remove the TF card.")
    print("Disconnect the seller's board. Connect only your v0.6 test board in FEL mode.")
    check_fel()
    if input("Type FLASH to confirm the NAND erase and installation: ").strip() != "FLASH":
        print("Cancelled.")
        return 1
    check_fel()
    flash()
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (OSError, RuntimeError, subprocess.SubprocessError) as error:
        raise SystemExit(f"Stopped: {error}") from None
    except (KeyboardInterrupt, EOFError):
        raise SystemExit("Stopped.") from None
