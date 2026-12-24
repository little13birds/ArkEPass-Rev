from pathlib import Path
import sys

path = Path(sys.argv[1])
text = path.read_text()
anchor = "remount_sd() {\n"
assert text.count(anchor) == 1
text = text.replace(anchor, """stop_background_music() {
    if [ -x /usr/bin/passport-music ]; then
        /usr/bin/passport-music --stop-background </dev/null >/dev/null 2>&1
    fi
}

remount_sd() {
    stop_background_music
""")
for anchor in ("                poweroff\n", "                if [ -x \"$SYSTEM_MAINTENANCE\" ]; then\n"):
    assert text.count(anchor) == 1, anchor
    text = text.replace(anchor, "                stop_background_music\n" + anchor)
anchor = "    stop)\n"
assert text.count(anchor) == 1
text = text.replace(anchor, anchor + "        stop_background_music\n")
path.write_text(text)
