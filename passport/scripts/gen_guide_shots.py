#!/usr/bin/env python3
"""Single-source guide shot generator & linter for quick_start-v2.

Source of truth: apps/applications/quick_start/assets/shots/360/*.jpg
Derived output:  <out>/180/*.jpg (generated deterministically via Pillow)
Checks:
  1. Every .shot_name referenced in topic_*.c exists in shots/360/
  2. Every shots/360/*.jpg is referenced by at least one topic page
  3. Every page .title fits CJK-equivalent width <= 12.5
  4. Non-empty, valid baseline JPEG at 360x640
"""
from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

from PIL import Image


def cjk_width(text: str) -> float:
    w = 0.0
    for ch in text:
        code = ord(ch)
        if (
            0x2E80 <= code <= 0x9FFF
            or 0xF900 <= code <= 0xFAFF
            or 0xFF00 <= code <= 0xFF60
            or 0x3000 <= code <= 0x303F
        ):
            w += 1.0
        else:
            w += 0.55
    return w


def parse_topics(topics_dir: Path) -> tuple[list[tuple[str, str]], list[tuple[str, str]]]:
    shot_refs: list[tuple[str, str]] = []
    titles: list[tuple[str, str]] = []
    entry_re = re.compile(
        r'\{\s*"([^"]+)"\s*,\s*(GUIDE_KIND_[A-Z_]+)\s*,\s*(NULL|"([^"]+)")',
        flags=re.DOTALL,
    )
    for path in sorted(topics_dir.glob("topic_*.c")):
        text = path.read_text(encoding="utf-8")
        for m in entry_re.finditer(text):
            titles.append((path.name, m.group(1)))
            if m.group(4):
                shot_refs.append((path.name, m.group(4)))
    return shot_refs, titles


def lint_guide(apps_root: Path, max_title_width: float = 12.5) -> int:
    qs_root = apps_root / "applications" / "quick_start"
    shots_360 = qs_root / "assets" / "shots" / "360"
    topics_dir = qs_root / "src" / "guide" / "topics"

    if not shots_360.is_dir():
        print(f"[FAIL] missing shots dir: {shots_360}", file=sys.stderr)
        return 1
    if not topics_dir.is_dir():
        print(f"[FAIL] missing topics dir: {topics_dir}", file=sys.stderr)
        return 1

    available = {}
    errors: list[str] = []
    for p in sorted(shots_360.glob("*.jpg")):
        try:
            with Image.open(p) as im:
                if im.size != (360, 640):
                    errors.append(f"bad resolution {p.name}: {im.size} (expected 360x640)")
        except Exception as exc:
            errors.append(f"corrupt jpeg {p.name}: {exc}")
        available[p.stem] = p

    shot_refs, titles = parse_topics(topics_dir)
    used = set()
    for fname, name in shot_refs:
        used.add(name)
        if name not in available:
            errors.append(f"missing shot referenced in {fname}: {name}.jpg")

    unused = sorted(set(available.keys()) - used)
    for name in unused:
        errors.append(f"unused shot in shots/360/: {name}.jpg")

    for fname, title in titles:
        # Topic titles can be short dir names or page titles; flag > max_title_width
        width = cjk_width(title)
        if width > max_title_width:
            errors.append(f"title too wide ({width:.2f} > {max_title_width}) in {fname}: {title!r}")

    if errors:
        print(f"[FAIL] guide lint found {len(errors)} issue(s):", file=sys.stderr)
        for err in errors:
            print(f"  - {err}", file=sys.stderr)
        return 1

    print(
        f"[PASS] guide lint: {len(available)} shots (0 missing, 0 unused), "
        f"{len(titles)} titles (<= {max_title_width} CJK eq.)"
    )
    return 0


def generate_180(src_360: Path, dst_180: Path, quality: int = 70) -> int:
    if not src_360.is_dir():
        print(f"[FAIL] missing source dir: {src_360}", file=sys.stderr)
        return 1
    dst_180.mkdir(parents=True, exist_ok=True)
    # Remove stale outputs not present in 360/
    src_files = {p.name: p for p in sorted(src_360.glob("*.jpg"))}
    for existing in dst_180.glob("*.jpg"):
        if existing.name not in src_files:
            existing.unlink()

    total_bytes = 0
    for name, src in src_files.items():
        out = dst_180 / name
        with Image.open(src) as im:
            resized = im.convert("RGB").resize((180, 320), Image.Resampling.LANCZOS)
            resized.save(out, format="JPEG", quality=quality, optimize=True, progressive=False)
        total_bytes += out.stat().st_size

    print(f"[OK] generated {len(src_files)} shots in {dst_180} ({total_bytes / 1024:.1f} KB)")
    return 0


def main() -> int:
    repo_root = Path(__file__).resolve().parents[1]
    ap = argparse.ArgumentParser()
    ap.add_argument("--apps-root", type=Path, default=repo_root / "apps")
    ap.add_argument("--check", action="store_true", help="lint shots and topic titles")
    ap.add_argument("--generate-180", type=Path, help="output dir for derived 180x320 JPEGs")
    ap.add_argument("--src-360", type=Path, help="override source 360/ directory")
    ap.add_argument("--quality", type=int, default=70)
    ap.add_argument("--max-title-width", type=float, default=12.5)
    args = ap.parse_args()

    rc = 0
    if args.check:
        rc = lint_guide(args.apps_root, args.max_title_width)
        if rc != 0:
            return rc
    if args.generate_180:
        src = args.src_360 or (
            args.apps_root / "applications" / "quick_start" / "assets" / "shots" / "360"
        )
        rc = generate_180(src, args.generate_180, args.quality)
    if not args.check and not args.generate_180:
        ap.print_help()
        return 2
    return rc


if __name__ == "__main__":
    raise SystemExit(main())
