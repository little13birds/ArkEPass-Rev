"""Extract only the Sonix UI bitmaps used by the first ePass player App.

Input: upstream/sonix-player/sonix-player/src/gui/shell/icons.c
The generated file remains GPL-3.0 licensed; see the upstream LICENSE.
"""

from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[4]
SOURCE = ROOT / "sonix-player/sonix-player/src/gui/shell/icons.c"
DEST = Path(__file__).resolve().parents[1] / "src/sonix_icons.c"
NAMES = (
    "icon_menu_all", "icon_menu_album", "icon_menu_artist",
    "icon_menu_album_artist", "icon_menu_genre", "icon_menu_year",
    "icon_menu_favourites", "icon_menu_most_played",
    "icon_menu_playlist", "icon_menu_explorer", "icon_music_note",
    "icon_skip_back", "icon_skip_forward", "icon_play", "icon_pause",
    "icon_repeat_off", "icon_repeat_all", "icon_repeat_one",
    "icon_shuffle", "icon_shuffle_repeat",
    "icon_ellipsis_vertical", "icon_search",
    "icon_heart", "icon_folder", "icon_list_queue",
)

text = SOURCE.read_text(encoding="utf-8")
chunks = ["/* Generated from SonixOS icons.c; GPL-3.0, see upstream LICENSE. */\n",
          '#include "sonix_icons.h"\n']
for name in NAMES:
    for declaration in (
        rf"static const uint8_t {name}_data\[\] = \{{.*?\n\}};",
        rf"const lv_image_dsc_t {name} = \{{.*?\n\}};",
    ):
        match = re.search(declaration, text, flags=re.S)
        if not match:
            raise SystemExit(f"missing {name}: {declaration}")
        chunks.append("\n" + match.group() + "\n")
DEST.write_text("".join(chunks), encoding="utf-8")
print(f"{DEST}: {DEST.stat().st_size} bytes")
