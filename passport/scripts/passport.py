#!/usr/bin/env python3
"""Unified cross-platform CLI for ArkEPass-Rev.

Subcommands:
  status      Show Git commits & dirty state of root/apps/launcher/fork
  lint        Run guide shot/title lint + PROJECT.md app table check
  docs        Regenerate PROJECT.md app table from appconfig.json
  sync        Push pinned commits of apps/ & launcher/ to remote build host via git bundle
  build       Lint -> git sync -> remote unified build (NAND + QEMU from same staging/) -> optional pull
  sim-build   Build Windows passport_sim (+ unit tests) into out/sim/ and optionally stage out/dist/
  capture     Run declarative QEMU guide screenshot capture into out/shots/
  flash       Flash NAND release with mandatory --erase-data and manifest board-rev safety check
  verify      Verify workspace cleanliness, manifest parity, and latest SHA256SUMS
"""
from __future__ import annotations

import argparse
import base64
import hashlib
import json
import os
import shutil
import subprocess
import sys
import tempfile
from datetime import datetime
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MANIFEST = json.loads((ROOT / "manifest.json").read_text(encoding="utf-8"))
_local_mf = ROOT / "manifest.local.json"
if _local_mf.is_file():
    _ovr = json.loads(_local_mf.read_text(encoding="utf-8"))
    for _k, _v in _ovr.items():
        if isinstance(_v, dict) and isinstance(MANIFEST.get(_k), dict):
            MANIFEST[_k].update(_v)
        else:
            MANIFEST[_k] = _v


def run(cmd: list[str], *, cwd: Path | None = None, check: bool = True, env: dict[str, str] | None = None) -> subprocess.CompletedProcess:
    return subprocess.run(cmd, cwd=cwd, check=check, env=env)


def git_info(repo: Path) -> tuple[str, str, bool]:
    if not (repo / ".git").exists():
        return ("missing", "missing", True)
    branch = subprocess.check_output(["git", "-C", str(repo), "rev-parse", "--abbrev-ref", "HEAD"], text=True).strip()
    sha = subprocess.check_output(["git", "-C", str(repo), "rev-parse", "--short", "HEAD"], text=True).strip()
    dirty = bool(subprocess.check_output(["git", "-C", str(repo), "status", "--porcelain"], text=True).strip())
    return (branch, sha, dirty)


def ssh_bash(script: str, *, capture: bool = False) -> subprocess.CompletedProcess:
    host = MANIFEST["build_host"]["ssh"]
    b64 = base64.b64encode(script.replace("\r\n", "\n").encode("utf-8")).decode("ascii")
    return subprocess.run(
        ["ssh", host, f"echo {b64} | base64 -d | bash"],
        check=True,
        text=True,
        capture_output=capture,
    )


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def cmd_status(_: argparse.Namespace) -> int:
    for label, p in (("root", ROOT), ("apps", ROOT / "apps"), ("launcher", ROOT / "launcher"), ("fork", ROOT / "fork")):
        br, sha, dirty = git_info(p)
        state = "DIRTY" if dirty else "clean"
        print(f"{label:<10} {br:<20} {sha:<10} {state}")
    return 0


def cmd_docs(args: argparse.Namespace) -> int:
    cmd = [sys.executable, str(ROOT / "scripts" / "sync_docs.py")]
    if args.check:
        cmd.append("--check")
    run(cmd)
    return 0


def cmd_lint(_: argparse.Namespace) -> int:
    run([sys.executable, str(ROOT / "scripts" / "gen_guide_shots.py"), "--check"])
    run([sys.executable, str(ROOT / "scripts" / "sync_docs.py"), "--check"])
    return 0


def sync_git_repo(name: str, local_repo: Path, remote_root: str, allow_dirty: bool) -> tuple[str, bool]:
    br, sha, dirty = git_info(local_repo)
    if dirty and not allow_dirty:
        raise RuntimeError(f"Repo '{name}' has uncommitted changes! Commit first or pass --allow-dirty.")
    host = MANIFEST["build_host"]["ssh"]
    with tempfile.TemporaryDirectory() as tmp:
        bundle = Path(tmp) / f"{name}.bundle"
        # Bundle HEAD strictly from Git objects (no untracked clutter, reproducible SHA)
        run(["git", "-C", str(local_repo), "bundle", "create", str(bundle), "HEAD"])
        ssh_bash(f"mkdir -p {remote_root}/out/bundles")
        run(["scp", "-q", str(bundle), f"{host}:{remote_root}/out/bundles/{name}.bundle"])
    ssh_bash(f"""
set -euo pipefail
repo={remote_root}/{name}
bundle={remote_root}/out/bundles/{name}.bundle
if [ ! -d "$repo/.git" ]; then
  rm -rf "$repo"
  git clone -q "$bundle" "$repo"
  git -C "$repo" checkout -q --detach HEAD
else
  git -C "$repo" fetch -q "$bundle" "+HEAD:refs/remotes/sync/HEAD"
  git -C "$repo" checkout -q --detach --force refs/remotes/sync/HEAD
  git -C "$repo" clean -fdq
fi
rm -f "$bundle"
echo "synced {name} -> $(git -C "$repo" rev-parse --short HEAD)"
""")
    return sha, dirty


def sync_control_files(remote_root: str) -> None:
    host = MANIFEST["build_host"]["ssh"]
    ssh_bash(f"mkdir -p {remote_root}/scripts {remote_root}/firmware/drivers {remote_root}/firmware/fonts {remote_root}/firmware/rootfs-overlay {remote_root}/firmware/scripts")
    run(["scp", "-q", str(ROOT / "manifest.json"), f"{host}:{remote_root}/manifest.json"])
    for f in ("pack_images.py", "gen_guide_shots.py"):
        run(["scp", "-q", str(ROOT / "scripts" / f), f"{host}:{remote_root}/scripts/{f}"])
    run(["scp", "-q", str(ROOT / "firmware" / "ubinize-rootfs.cfg"), f"{host}:{remote_root}/firmware/ubinize-rootfs.cfg"])
    for sub in ("drivers", "fonts", "rootfs-overlay", "scripts"):
        sub_dir = ROOT / "firmware" / sub
        if not sub_dir.is_dir():
            continue
        for p in sub_dir.iterdir():
            if p.is_file():
                run(["scp", "-q", str(p), f"{host}:{remote_root}/firmware/{sub}/{p.name}"])


def cmd_sync(args: argparse.Namespace) -> int:
    remote_root = MANIFEST["build_host"]["remote_root"]
    sync_git_repo("apps", ROOT / "apps", remote_root, args.allow_dirty)
    sync_git_repo("launcher", ROOT / "launcher", remote_root, args.allow_dirty)
    sync_control_files(remote_root)
    return 0


def cmd_build(args: argparse.Namespace) -> int:
    if not args.skip_lint:
        cmd_lint(args)
    remote_root = MANIFEST["build_host"]["remote_root"]
    apps_sha, apps_dirty = sync_git_repo("apps", ROOT / "apps", remote_root, args.allow_dirty)
    launcher_sha, launcher_dirty = sync_git_repo("launcher", ROOT / "launcher", remote_root, args.allow_dirty)
    sync_control_files(remote_root)
    dirty = apps_dirty or launcher_dirty
    flags = [
        f"--rev {args.rev}",
        f"--apps-sha {apps_sha}",
        f"--launcher-sha {launcher_sha}",
    ]
    if dirty:
        flags.append("--dirty")
    if args.include_720_shots:
        flags.append("--include-720-shots")
    if args.no_qemu:
        flags.append("--no-qemu")
    if args.jobs:
        flags.append(f"--jobs {args.jobs}")
    flag_str = " ".join(flags)
    ssh_bash(f"""
set -euo pipefail
python3 {remote_root}/scripts/pack_images.py {flag_str}
""")
    if args.pull:
        host = MANIFEST["build_host"]["ssh"]
        latest = ssh_bash(
            f"ls -dt {remote_root}/out/firmware/a3.0-rc2-{args.rev}-nand-* | head -n 1",
            capture=True,
        ).stdout.strip()
        rel_name = Path(latest).name
        local_fw = ROOT / "out" / "firmware" / rel_name
        local_fw.mkdir(parents=True, exist_ok=True)
        for fname in ("boot.itb", "rootfs_ubi.img", "release-manifest.json", "SHA256SUMS"):
            run(["scp", "-q", f"{host}:{latest}/{fname}", str(local_fw / fname)])
        # Verify pulled checksums locally
        for line in (local_fw / "SHA256SUMS").read_text(encoding="utf-8").splitlines():
            if not line.strip():
                continue
            exp, rel = line.split(None, 1)
            act = sha256_file(local_fw / rel.lstrip("*"))
            if act != exp:
                raise RuntimeError(f"Pulled SHA256 mismatch for {rel}: {act} != {exp}")
        print(f"[OK] Pulled & verified NAND release: {local_fw}")
        if not args.no_qemu:
            local_qemu = ROOT / "out" / "qemu"
            local_qemu.mkdir(parents=True, exist_ok=True)
            run(["scp", "-q", f"{host}:{remote_root}/out/qemu/qemu-rootfs.ext4", str(local_qemu / "qemu-rootfs.ext4")])
            run(["scp", "-q", f"{host}:{remote_root}/qemu-base/zImage", str(local_qemu / "zImage")])
            print(f"[OK] Pulled QEMU artifacts: {local_qemu}")
    return 0


def cmd_sim_build(args: argparse.Namespace) -> int:
    src = ROOT / "tools" / "passport_sim"
    bld = ROOT / "out" / "sim"
    run(["cmake", "-S", str(src), "-B", str(bld), f"-DPASSPORT_SIM_BUILD_TESTS={'OFF' if args.no_tests else 'ON'}"])
    run(["cmake", "--build", str(bld), "--config", "Release", "--parallel"])
    if not args.no_tests:
        run(["ctest", "--test-dir", str(bld), "-C", "Release", "--output-on-failure"])
    if args.dist:
        dist = ROOT / "out" / "dist" / "passport_sim"
        dist.mkdir(parents=True, exist_ok=True)
        rel_bin = bld / "Release"
        for f in rel_bin.glob("*.dll"):
            shutil.copy2(f, dist / f.name)
        shutil.copy2(rel_bin / "passport_sim.exe", dist / "passport_sim.exe")
        for sub in ("assets", "runtime"):
            src_sub = src / sub
            if src_sub.is_dir():
                dst_sub = dist / sub
                if dst_sub.exists():
                    shutil.rmtree(dst_sub)
                shutil.copytree(src_sub, dst_sub)
        qemu_dst = dist / "qemu"
        qemu_dst.mkdir(parents=True, exist_ok=True)
        for qf in ("qemu-rootfs.ext4", "zImage"):
            p = ROOT / "out" / "qemu" / qf
            if p.is_file():
                shutil.copy2(p, qemu_dst / qf)
        shutil.copy2(src / "build_sd_img.py", dist / "build_sd_img.py")
        print(f"[OK] Staged portable simulator: {dist}")
    return 0


def cmd_flash(args: argparse.Namespace) -> int:
    fw_root = ROOT / "out" / "firmware"
    if args.release == "latest":
        cands = sorted(fw_root.glob(f"a3.0-rc2-{args.rev}-nand-*"), key=lambda p: p.stat().st_mtime, reverse=True)
        if not cands:
            raise RuntimeError(f"No built NAND release found for {args.rev} under {fw_root}")
        rel_dir = cands[0]
    else:
        rel_dir = Path(args.release)
        if not rel_dir.is_absolute():
            rel_dir = ROOT / rel_dir

    mf = json.loads((rel_dir / "release-manifest.json").read_text(encoding="utf-8"))
    if mf.get("board_rev") != args.rev:
        raise RuntimeError(f"Board rev mismatch! Release is {mf.get('board_rev')}, requested {args.rev}.")

    log_dir = ROOT / MANIFEST["flash_policy"]["log_dir"]
    log_dir.mkdir(parents=True, exist_ok=True)
    flash_tmp = ROOT / "out" / "flash_tmp"
    flash_tmp.mkdir(parents=True, exist_ok=True)
    ts = datetime.now().strftime("%Y%m%d-%H%M%S")
    log_file = log_dir / f"flash-{args.rev}-{ts}-erase.log"

    env = os.environ.copy()
    env["TMP"] = str(flash_tmp)
    env["TEMP"] = str(flash_tmp)
    cmd = [
        sys.executable,
        str(ROOT / "tools" / "epass_flasher_V2" / "flash_rev1_nand.py"),
        "--release", str(rel_dir),
        "--window",
        "--erase-data",
        "--log", str(log_file),
    ]
    if args.readback:
        cmd.append("--readback")
    run(cmd, cwd=ROOT, env=env)
    return 0


def cmd_verify(_: argparse.Namespace) -> int:
    cmd_lint(argparse.Namespace())
    cmd_status(argparse.Namespace())
    fw_root = ROOT / "out" / "firmware"
    if fw_root.is_dir():
        for rel in sorted(fw_root.glob("a3.0-rc2-*-nand-*")):
            sums = rel / "SHA256SUMS"
            if sums.is_file():
                for line in sums.read_text(encoding="utf-8").splitlines():
                    if not line.strip():
                        continue
                    exp, name = line.split(None, 1)
                    act = sha256_file(rel / name.lstrip("*"))
                    assert act == exp, f"{rel.name}/{name} SHA256 mismatch!"
                print(f"[PASS] {rel.name} SHA256SUMS")
    return 0


def main() -> int:
    ap = argparse.ArgumentParser(description="ArkEPass-Rev unified workflow CLI")
    sub = ap.add_subparsers(dest="cmd", required=True)

    sub.add_parser("status").set_defaults(func=cmd_status)
    sub.add_parser("lint").set_defaults(func=cmd_lint)
    sub.add_parser("verify").set_defaults(func=cmd_verify)

    p_docs = sub.add_parser("docs")
    p_docs.add_argument("--check", action="store_true")
    p_docs.set_defaults(func=cmd_docs)

    p_sync = sub.add_parser("sync")
    p_sync.add_argument("--allow-dirty", action="store_true")
    p_sync.set_defaults(func=cmd_sync)

    p_build = sub.add_parser("build")
    p_build.add_argument("--rev", choices=("rev1", "rev2"), default="rev1")
    p_build.add_argument("--allow-dirty", action="store_true")
    p_build.add_argument("--skip-lint", action="store_true")
    p_build.add_argument("--include-720-shots", action="store_true")
    p_build.add_argument("--no-qemu", action="store_true")
    p_build.add_argument("--pull", action="store_true")
    p_build.add_argument("--jobs", type=int, default=0)
    p_build.set_defaults(func=cmd_build)

    p_sim = sub.add_parser("sim-build")
    p_sim.add_argument("--no-tests", action="store_true")
    p_sim.add_argument("--dist", action="store_true")
    p_sim.set_defaults(func=cmd_sim_build)

    p_flash = sub.add_parser("flash")
    p_flash.add_argument("--rev", choices=("rev1", "rev2"), required=True)
    p_flash.add_argument("--release", default="latest")
    p_flash.add_argument("--readback", action="store_true")
    p_flash.set_defaults(func=cmd_flash)

    args = ap.parse_args()
    return args.func(args)


if __name__ == "__main__":
    raise SystemExit(main())
