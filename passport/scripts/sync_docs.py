#!/usr/bin/env python3
"""Generate or verify the built-in app table in PROJECT.md from appconfig.json."""
from __future__ import annotations

import argparse
import json
import re
import sys
from pathlib import Path

BEGIN_MARKER = "<!-- BEGIN_APP_TABLE -->"
END_MARKER = "<!-- END_APP_TABLE -->"


def build_table(repo_root: Path) -> str:
    manifest = json.loads((repo_root / "manifest.json").read_text(encoding="utf-8"))
    apps_dir = repo_root / manifest["repos"]["apps"]["path"] / "applications"
    rows = [
        "| 应用 | 目录 / 可执行文件 | 版本 | 简介 |",
        "| --- | --- | --- | --- |",
    ]
    for slug in manifest["apps"]:
        cfg_path = apps_dir / slug / "appconfig.json"
        cfg = json.loads(cfg_path.read_text(encoding="utf-8"))
        name = cfg.get("name", slug)
        ver = cfg.get("app_ver", "?")
        exe = cfg.get("executable", {}).get("file", slug)
        desc = " ".join(str(cfg.get("description", "")).splitlines()).strip()
        if len(desc) > 48:
            desc = desc[:47] + "…"
        rows.append(f"| {name} | `{exe}` | `v{ver}` | {desc} |")
    return "\n".join(rows)


def main() -> int:
    repo_root = Path(__file__).resolve().parents[1]
    ap = argparse.ArgumentParser()
    ap.add_argument("--check", action="store_true")
    args = ap.parse_args()

    doc = repo_root / "PROJECT.md"
    text = doc.read_text(encoding="utf-8")
    pattern = re.compile(
        re.escape(BEGIN_MARKER) + r".*?" + re.escape(END_MARKER),
        flags=re.DOTALL,
    )
    if not pattern.search(text):
        print(f"[FAIL] missing {BEGIN_MARKER} .. {END_MARKER} in {doc}", file=sys.stderr)
        return 1

    replacement = f"{BEGIN_MARKER}\n{build_table(repo_root)}\n{END_MARKER}"
    updated = pattern.sub(replacement, text, count=1)

    if args.check:
        if updated != text:
            print("[FAIL] PROJECT.md app table is out of sync; run `python scripts/sync_docs.py`", file=sys.stderr)
            return 1
        print("[PASS] PROJECT.md app table matches appconfig.json")
        return 0

    doc.write_text(updated, encoding="utf-8")
    print("[OK] updated PROJECT.md app table from appconfig.json")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
