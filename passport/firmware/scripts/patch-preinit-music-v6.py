#!/usr/bin/env python3
"""Clear copied-up app binaries before mounting the persistent OverlayFS upper."""

from pathlib import Path
import json
import re
import sys

path = Path(sys.argv[1])
source = path.read_text()
anchor = "mkdir -p /overlay/upper /overlay/work || die \"cannot create upper/work\"\n"
assert source.count(anchor) == 1
insertion = """
# A prior launcher scan chmods app binaries and copies them into the upper
# layer. Remove older player copies on upgrade so the new versioned binary runs.
music_migration=/overlay/upper/.music_v7_migration_20261207
if [ ! -e "$music_migration" ]; then
    rm -f /overlay/upper/app/sonix_music-v7/sonix_music-v7 \\
          /overlay/upper/app/sonix_music-v7/appconfig.json \\
          /overlay/upper/app/sonix_music-v7/icon.png
    for old_sonix in /overlay/upper/app/sonix_music-v*; do
        [ "$old_sonix" != "/overlay/upper/app/sonix_music-v7" ] && [ -d "$old_sonix" ] && rm -rf "$old_sonix"
    done
    for old_player in /overlay/upper/app/music_player-v*; do
        [ -d "$old_player" ] && rm -rf "$old_player"
    done
    touch "$music_migration" || die "cannot mark music v7 migration"
fi
"""
if len(sys.argv) >= 3:
    updates = {}
    for config in Path(sys.argv[2]).glob("*/appconfig.json"):
        app = json.loads(config.read_text(encoding="utf-8"))
        executable = app["executable"]["file"]
        match = re.fullmatch(
            r"(video_player|imu_cube|wallpaper_3d|sonix_music|recorder|ebook_reader|image_viewer|emulator|quick_start)-v([1-9][0-9]*)",
            executable,
        )
        if match:
            updates[match[1]] = int(match[2])
    if "video_player" in updates:
        insertion += """
# Keep replaced built-in app directories outside the launcher's scan root.
# An old launcher chmod can copy a directory and just its executable into upper.
retire_passport_app() {
    [ -e "$1" ] || [ -L "$1" ] || return 0
    local stash retired
    stash=/overlay/retired-passport-apps
    mkdir -p "$stash" || return 1
    retired=$(mktemp -d "$stash/${1##*/}.XXXXXX") || return 1
    mv -- "$1" "$retired/" || return 1
}
retire_passport_versions() {
    local dir version
    for dir in /overlay/upper/app/"$1"-v*; do
        version=${dir##*-v}
        case "$version" in
            ""|*[!0-9]*) continue ;;
        esac
        if [ "$version" -lt "$2" ]; then
            retire_passport_app "$dir" || echo "Cannot retire $dir" >&2
        fi
    done
}
if [ -d /overlay/upper/app ] && [ ! -L /overlay/upper/app ]; then
    retire_passport_app /overlay/upper/app/video_player || echo "Cannot retire old video player" >&2
"""
        for name, version in sorted(updates.items()):
            insertion += f"    retire_passport_versions {name} {version}\n"
        insertion += "fi\n"
        if len(sys.argv) == 4 and sys.argv[3] == "--wallpaper-audio":
            insertion += """
# An older launcher may have copied these two built-in executables into upper.
launcher_migration=/overlay/upper/.passport_media_order_launcher_v1
if [ ! -e "$launcher_migration" ] && [ ! -L /overlay/upper/root ]; then
    if retire_passport_app /overlay/upper/root/app_360 &&
       retire_passport_app /overlay/upper/root/app_720; then
        touch "$launcher_migration"
    fi
fi
"""

path.write_text(source.replace(anchor, anchor + insertion, 1))
