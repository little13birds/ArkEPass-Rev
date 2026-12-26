"""Download Depth-Anything-3 flagship checkpoint (DA3NESTED-GIANT-LARGE-1.1) from hf-mirror with resume and progress bar."""

from __future__ import annotations

import argparse
import json
import struct
import time
import urllib.error
import urllib.request
from pathlib import Path

HF_MIRROR = "https://hf-mirror.com"
REPO_ID = "depth-anything/DA3NESTED-GIANT-LARGE-1.1"
FILES = [
    "config.json",
    "model.safetensors",
]


def format_bytes(n: float) -> str:
    for unit in ("B", "KB", "MB", "GB"):
        if n < 1024.0 or unit == "GB":
            return f"{n:.2f} {unit}"
        n /= 1024.0
    return f"{n:.2f} GB"


def download_file(url: str, dst: Path, use_system_proxy: bool = False) -> None:
    dst.parent.mkdir(parents=True, exist_ok=True)
    part = dst.with_name(dst.name + ".part")
    if dst.exists() and not part.exists():
        # Convert an earlier partial curl target into .part so we can resume/verify cleanly.
        if dst.name == "config.json" and dst.stat().st_size > 100:
            try:
                json.loads(dst.read_text(encoding="utf-8"))
                print(f"[SKIP] {dst.name} already valid ({dst.stat().st_size} bytes)")
                return
            except Exception:
                pass
        dst.replace(part)

    opener = (
        urllib.request.build_opener()
        if use_system_proxy
        else urllib.request.build_opener(urllib.request.ProxyHandler({}))
    )

    existing = part.stat().st_size if part.exists() else 0
    headers = {"User-Agent": "Mozilla/5.0"}
    if existing > 0:
        headers["Range"] = f"bytes={existing}-"

    req = urllib.request.Request(url, headers=headers)
    try:
        resp = opener.open(req, timeout=30)
    except urllib.error.HTTPError as exc:
        if exc.code == 416 and existing > 0:
            part.replace(dst)
            print(f"[DONE] {dst.name} already complete ({existing} bytes)")
            return
        raise

    status = getattr(resp, "status", 200)
    content_len = resp.headers.get("Content-Length")
    total_remaining = int(content_len) if content_len else None

    if status == 206:
        total_size = (existing + total_remaining) if total_remaining is not None else None
        mode = "ab"
        downloaded = existing
        print(f"[RESUME] {dst.name} from {format_bytes(existing)}")
    else:
        total_size = total_remaining
        mode = "wb"
        downloaded = 0
        print(f"[START]  {dst.name} ({format_bytes(total_size) if total_size else 'unknown size'})")

    chunk_size = 1024 * 1024  # 1 MiB
    start_t = time.monotonic()
    last_print = 0.0
    session_bytes = 0

    with resp, part.open(mode) as f:
        while True:
            buf = resp.read(chunk_size)
            if not buf:
                break
            f.write(buf)
            downloaded += len(buf)
            session_bytes += len(buf)

            now = time.monotonic()
            if now - last_print >= 0.25:
                elapsed = max(now - start_t, 1e-3)
                speed = session_bytes / elapsed
                if total_size:
                    pct = min(100.0, downloaded * 100.0 / total_size)
                    eta = (total_size - downloaded) / max(speed, 1.0)
                    bar_len = 28
                    filled = int(bar_len * pct / 100.0)
                    bar = "=" * filled + ">" * (1 if filled < bar_len else 0) + " " * max(0, bar_len - filled - 1)
                    print(
                        f"\r[{bar}] {pct:5.1f}%  {format_bytes(downloaded)}/{format_bytes(total_size)}  "
                        f"{format_bytes(speed)}/s  ETA {int(eta)}s   ",
                        end="",
                        flush=True,
                    )
                else:
                    print(f"\r{format_bytes(downloaded)}  {format_bytes(speed)}/s   ", end="", flush=True)
                last_print = now

    print()
    if total_size is not None and downloaded != total_size:
        raise RuntimeError(f"Incomplete download for {dst.name}: got {downloaded}, expected {total_size}")

    part.replace(dst)
    print(f"[OK] {dst} ({dst.stat().st_size:,} bytes)")


def verify_safetensors(path: Path) -> None:
    with path.open("rb") as f:
        hdr_len = struct.unpack("<Q", f.read(8))[0]
        hdr_bytes = f.read(hdr_len)
        meta = json.loads(hdr_bytes.decode("utf-8"))
    print(f"[VERIFY] {path.name}: valid safetensors header ({len(meta)} tensors, size={path.stat().st_size:,} bytes)")


def main() -> None:
    parser = argparse.ArgumentParser(description="Download DA3NESTED-GIANT-LARGE-1.1 from hf-mirror")
    parser.add_argument(
        "--out-dir",
        type=Path,
        default=Path(r"<repo>/wp\models\DA3NESTED-GIANT-LARGE-1.1"),
    )
    parser.add_argument("--mirror", default=HF_MIRROR)
    parser.add_argument("--use-system-proxy", action="store_true", help="Respect system HTTP/HTTPS proxy")
    args = parser.parse_args()

    print(f"Mirror : {args.mirror}")
    print(f"Repo   : {REPO_ID}")
    print(f"Target : {args.out_dir}\n")

    for name in FILES:
        url = f"{args.mirror.rstrip('/')}/{REPO_ID}/resolve/main/{name}"
        dst = args.out_dir / name
        for attempt in range(1, 6):
            try:
                download_file(url, dst, use_system_proxy=args.use_system_proxy)
                break
            except Exception as exc:
                print(f"\n[WARN] Attempt {attempt}/5 failed for {name}: {exc}")
                if attempt == 5:
                    raise
                time.sleep(2.0)

    json.loads((args.out_dir / "config.json").read_text(encoding="utf-8"))
    verify_safetensors(args.out_dir / "model.safetensors")
    print("\nAll DA3NESTED-GIANT-LARGE-1.1 files downloaded and verified!")


if __name__ == "__main__":
    main()
