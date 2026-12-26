#!/usr/bin/env python3
"""Build a superfloppy FAT32 disk image (with full UTF-16LE LFN support) from a folder.

Zero third-party dependencies, no admin rights required, streams files directly
to disk so multi-GB SD card mirrors (music/video/assets) use minimal RAM.
Linux guest mounts directly with: mount -t vfat -o iocharset=utf8 /dev/vdb /sd
"""
from __future__ import annotations

import argparse
import os
import struct
import sys
import time
from dataclasses import dataclass, field
from typing import Dict, List, Optional, Set, Tuple

SECTOR_SIZE = 512
RESERVED_SECTORS = 32
NUM_FATS = 2
ROOT_CLUSTER = 2
FAT_EOC = 0x0FFFFFFF
ATTR_RO = 0x01
ATTR_DIR = 0x10
ATTR_ARCHIVE = 0x20
ATTR_LFN = 0x0F

SKIP_NAMES = {"system volume information", "found.000", "$recycle.bin"}


def sfn_checksum(sfn11: bytes) -> int:
    s = 0
    for b in sfn11:
        s = (((s & 1) << 7) | (s >> 1)) + b
        s &= 0xFF
    return s


def _sanitize_sfn_chars(text: str) -> str:
    out = []
    for ch in text.upper():
        code = ord(ch)
        if 0x20 < code < 0x80 and ch not in '."/\\[]:;=,+*?<>\'| ':
            out.append(ch)
        elif ch in " .":
            continue
        else:
            out.append("_")
    return "".join(out)


def make_unique_sfn(name: str, used: Set[bytes]) -> bytes:
    if "." in name and not name.startswith("."):
        base, ext = name.rsplit(".", 1)
    else:
        base, ext = name, ""
    sb = _sanitize_sfn_chars(base) or "F"
    se = _sanitize_sfn_chars(ext)[:3]
    pure_ascii_short = (
        all(0x20 <= ord(c) < 0x80 and c not in '"/\\[]:;=,+*?<>\'| ' for c in name)
        and len(base) <= 8
        and len(ext) <= 3
        and name == name.upper()
        and base.count(".") == 0
    )
    if pure_ascii_short and sb:
        cand = sb.ljust(8).encode("ascii") + se.ljust(3).encode("ascii")
        if cand not in used:
            used.add(cand)
            return cand
    for idx in range(1, 999999):
        suffix = f"~{idx}"
        prefix_len = max(1, 8 - len(suffix))
        cand_base = (sb[:prefix_len] + suffix).ljust(8)
        cand = cand_base.encode("ascii") + se.ljust(3).encode("ascii")
        if cand not in used:
            used.add(cand)
            return cand
    raise RuntimeError(f"Cannot allocate unique SFN for {name!r}")


def encode_lfn_entries(name: str, sfn11: bytes) -> bytes:
    u16 = name.encode("utf-16-le") + b"\x00\x00"
    rem = len(u16) % 26
    if rem:
        u16 += b"\xff" * (26 - rem)
    chunks = [u16[i : i + 26] for i in range(0, len(u16), 26)]
    chk = sfn_checksum(sfn11)
    out = bytearray()
    for i in range(len(chunks), 0, -1):
        ord_byte = i | (0x40 if i == len(chunks) else 0)
        c = chunks[i - 1]
        # FAT32 LFN struct (32 bytes):
        # 0: ord(B), 1..10: name1(10s), 11: attr(B=0x0F), 12: type(B=0),
        # 13: chksum(B), 14..25: name2(12s), 26..27: fstClusLO(H=0), 28..31: name3(4s)
        out += struct.pack("<B10sBBB12sH4s", ord_byte, c[0:10], ATTR_LFN, 0, chk, c[10:22], 0, c[22:26])
    return bytes(out)


def dos_datetime(ts: float) -> Tuple[int, int]:
    tm = time.localtime(ts)
    year = max(1980, min(2107, tm.tm_year))
    d_date = ((year - 1980) << 9) | (tm.tm_mon << 5) | tm.tm_mday
    d_time = (tm.tm_hour << 11) | (tm.tm_min << 5) | (tm.tm_sec // 2)
    return d_time, d_date


def make_dir_entry(sfn11: bytes, attr: int, cluster: int, size: int, mtime: float) -> bytes:
    d_time, d_date = dos_datetime(mtime)
    return struct.pack(
        "<11sBBBHHHHHHHI",
        sfn11,
        attr,
        0,
        0,
        d_time,
        d_date,
        d_date,
        (cluster >> 16) & 0xFFFF,
        d_time,
        d_date,
        cluster & 0xFFFF,
        size & 0xFFFFFFFF,
    )


@dataclass
class Node:
    name: str
    src_path: str
    is_dir: bool
    size: int = 0
    mtime: float = 0.0
    children: List["Node"] = field(default_factory=list)
    cluster: int = 0
    data_clusters: int = 0
    parent_cluster: int = 0
    sfn11: bytes = b""
    dir_bytes: bytes = b""


def scan_tree(root: str, name: str = "") -> Node:
    st = os.stat(root)
    node = Node(name=name, src_path=root, is_dir=True, mtime=st.st_mtime)
    try:
        entries = sorted(os.scandir(root), key=lambda e: e.name.lower())
    except OSError as exc:
        print(f"WARN: cannot scan {root}: {exc}", file=sys.stderr)
        return node
    for e in entries:
        if e.name.lower() in SKIP_NAMES:
            continue
        if e.is_dir(follow_symlinks=False):
            node.children.append(scan_tree(e.path, e.name))
        elif e.is_file(follow_symlinks=False):
            est = e.stat(follow_symlinks=False)
            if est.st_size >= 0xFFFFFFFF:
                print(f"SKIP >4GB FAT32 file: {e.path}", file=sys.stderr)
                continue
            node.children.append(
                Node(name=e.name, src_path=e.path, is_dir=False, size=est.st_size, mtime=est.st_mtime)
            )
    return node


def build_image(src_dir: str, out_img: str, headroom_mb: int = 512, spc: int = 32, label: str = "PASSPORT_SD") -> None:
    t0 = time.time()
    cluster_size = spc * SECTOR_SIZE
    print(f"Scanning {src_dir} ...")
    root = scan_tree(src_dir)

    all_nodes: List[Node] = []
    file_count = 0
    dir_count = 0
    total_file_bytes = 0

    def collect(d: Node) -> None:
        nonlocal file_count, dir_count, total_file_bytes
        all_nodes.append(d)
        for ch in d.children:
            if ch.is_dir:
                dir_count += 1
                collect(ch)
            else:
                file_count += 1
                total_file_bytes += ch.size
                all_nodes.append(ch)

    collect(root)
    print(f"Found {dir_count} dirs, {file_count} files, {total_file_bytes / (1024*1024):.1f} MB")

    # Pre-assign SFNs and exact directory entry byte sizes
    def assign_names(d: Node) -> None:
        used: Set[bytes] = set()
        raw_len = 64  # "." and ".." (for root we keep volume label instead, 32 bytes)
        if d is root:
            raw_len = 32  # volume label entry
        for ch in d.children:
            ch.sfn11 = make_unique_sfn(ch.name, used)
            lfn_len = len(encode_lfn_entries(ch.name, ch.sfn11))
            raw_len += lfn_len + 32
            if ch.is_dir:
                assign_names(ch)
        d.data_clusters = max(1, (raw_len + cluster_size - 1) // cluster_size)

    assign_names(root)

    # Allocate contiguous clusters for every directory and non-empty file
    next_cluster = ROOT_CLUSTER
    fat_chains: List[Tuple[int, int]] = []  # (start_cluster, count)

    def alloc_clusters(n: int) -> int:
        nonlocal next_cluster
        start = next_cluster
        next_cluster += n
        fat_chains.append((start, n))
        return start

    root.cluster = alloc_clusters(root.data_clusters)
    root.parent_cluster = 0

    def assign_clusters(d: Node) -> None:
        for ch in d.children:
            if ch.is_dir:
                ch.cluster = alloc_clusters(ch.data_clusters)
                ch.parent_cluster = 0 if d is root else d.cluster
                assign_clusters(ch)
            else:
                if ch.size == 0:
                    ch.cluster = 0
                    ch.data_clusters = 0
                else:
                    ch.data_clusters = (ch.size + cluster_size - 1) // cluster_size
                    ch.cluster = alloc_clusters(ch.data_clusters)

    assign_clusters(root)
    used_clusters = next_cluster - 2
    headroom_clusters = max(1024, (headroom_mb * 1024 * 1024) // cluster_size)
    # Ensure FAT32 (>= 65525 clusters)
    total_clusters = max(66000, used_clusters + headroom_clusters)
    fat_sectors = ((total_clusters + 2) * 4 + SECTOR_SIZE - 1) // SECTOR_SIZE
    data_start_sector = RESERVED_SECTORS + NUM_FATS * fat_sectors
    total_sectors = data_start_sector + total_clusters * spc

    print(
        f"Image geometry: {total_sectors * SECTOR_SIZE / (1024*1024):.1f} MB "
        f"({total_clusters} clusters x {cluster_size // 1024} KB, used {used_clusters}, "
        f"FAT {fat_sectors * SECTOR_SIZE // 1024} KB x2)"
    )

    os.makedirs(os.path.dirname(os.path.abspath(out_img)), exist_ok=True)
    tmp_img = out_img + ".tmp"
    with open(tmp_img, "wb") as f:
        # Pre-size file (sparse on NTFS until written, fast)
        f.seek(total_sectors * SECTOR_SIZE - 1)
        f.write(b"\x00")

        # 1. Boot sector (BPB) at sector 0 and backup at sector 6
        vol_label = label.upper()[:11].ljust(11).encode("ascii")
        vol_id = int(time.time()) & 0xFFFFFFFF
        bpb = bytearray(SECTOR_SIZE)
        bpb[0:3] = b"\xEB\x58\x90"
        bpb[3:11] = b"MSDOS5.0"
        struct.pack_into(
            "<HBHBHHBHHHII",
            bpb,
            11,
            SECTOR_SIZE,
            spc,
            RESERVED_SECTORS,
            NUM_FATS,
            0,  # root entry count (0 for FAT32)
            0,  # total sectors 16
            0xF8,  # media
            0,  # FAT size 16
            63,  # sectors/track
            255,  # heads
            0,  # hidden sectors
            total_sectors,
        )
        struct.pack_into(
            "<IHHIHH12sBBBI11s8s",
            bpb,
            36,
            fat_sectors,
            0,  # ext flags
            0,  # fs version
            ROOT_CLUSTER,
            1,  # FSInfo sector
            6,  # backup boot sector
            b"\x00" * 12,
            0x80,
            0,
            0x29,
            vol_id,
            vol_label,
            b"FAT32   ",
        )
        bpb[510:512] = b"\x55\xAA"
        f.seek(0)
        f.write(bpb)
        f.seek(6 * SECTOR_SIZE)
        f.write(bpb)

        # 2. FSInfo sector at sector 1
        fsi = bytearray(SECTOR_SIZE)
        struct.pack_into("<I", fsi, 0, 0x41615252)
        struct.pack_into("<I", fsi, 484, 0x61417272)
        struct.pack_into("<II", fsi, 488, total_clusters - used_clusters, next_cluster)
        struct.pack_into("<I", fsi, 508, 0xAA550000)
        f.seek(SECTOR_SIZE)
        f.write(fsi)

        # 3. Build and write FAT tables (two copies)
        fat = bytearray(fat_sectors * SECTOR_SIZE)
        struct.pack_into("<II", fat, 0, 0x0FFFFFF8, 0xFFFFFFFF)
        for start, count in fat_chains:
            for i in range(count - 1):
                struct.pack_into("<I", fat, (start + i) * 4, start + i + 1)
            struct.pack_into("<I", fat, (start + count - 1) * 4, FAT_EOC)
        for copy_idx in range(NUM_FATS):
            f.seek((RESERVED_SECTORS + copy_idx * fat_sectors) * SECTOR_SIZE)
            f.write(fat)
        del fat

        # Helper to seek to cluster byte offset
        def cluster_offset(clus: int) -> int:
            return (data_start_sector + (clus - 2) * spc) * SECTOR_SIZE

        # 4. Write directories
        def write_dir(d: Node) -> None:
            buf = bytearray()
            if d is root:
                buf += make_dir_entry(vol_label, 0x08, 0, 0, d.mtime)
            else:
                buf += make_dir_entry(b".          ", ATTR_DIR, d.cluster, 0, d.mtime)
                buf += make_dir_entry(b"..         ", ATTR_DIR, d.parent_cluster, 0, d.mtime)
            for ch in d.children:
                buf += encode_lfn_entries(ch.name, ch.sfn11)
                attr = ATTR_DIR if ch.is_dir else ATTR_ARCHIVE
                buf += make_dir_entry(ch.sfn11, attr, ch.cluster, 0 if ch.is_dir else ch.size, ch.mtime)
            padded_len = d.data_clusters * cluster_size
            if len(buf) < padded_len:
                buf += b"\x00" * (padded_len - len(buf))
            f.seek(cluster_offset(d.cluster))
            f.write(buf)
            for ch in d.children:
                if ch.is_dir:
                    write_dir(ch)

        write_dir(root)

        # 5. Stream file contents
        written = 0
        last_log = time.time()
        chunk_sz = 4 * 1024 * 1024

        def write_files(d: Node) -> None:
            nonlocal written, last_log
            for ch in d.children:
                if ch.is_dir:
                    write_files(ch)
                    continue
                if ch.size == 0:
                    continue
                f.seek(cluster_offset(ch.cluster))
                with open(ch.src_path, "rb") as src:
                    while True:
                        data = src.read(chunk_sz)
                        if not data:
                            break
                        f.write(data)
                        written += len(data)
                now = time.time()
                if now - last_log >= 2.0:
                    pct = 100.0 * written / max(1, total_file_bytes)
                    print(f"  writing {pct:5.1f}% ({written / (1024*1024):.0f}/{total_file_bytes / (1024*1024):.0f} MB)")
                    last_log = now

        write_files(root)

    os.replace(tmp_img, out_img)
    print(f"DONE: {out_img} ({os.path.getsize(out_img) / (1024*1024):.1f} MB) in {time.time() - t0:.1f}s")


def main() -> int:
    ap = argparse.ArgumentParser(description="Build FAT32 image from directory")
    ap.add_argument("src_dir", help="Source SD folder")
    ap.add_argument("out_img", help="Output FAT32 image path")
    ap.add_argument("--headroom-mb", type=int, default=512, help="Extra free space in MB")
    ap.add_argument("--spc", type=int, default=32, help="Sectors per cluster (default 32 = 16KB)")
    args = ap.parse_args()
    if not os.path.isdir(args.src_dir):
        print(f"ERROR: source directory not found: {args.src_dir}", file=sys.stderr)
        return 1
    build_image(args.src_dir, args.out_img, headroom_mb=args.headroom_mb, spc=args.spc)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
