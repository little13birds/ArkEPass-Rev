"""Generate the small, static pronunciation lookup used by the device search.

Source: Unicode 17.0 Unihan_Readings.txt (Unicode License v3).
Only the first Mandarin, Japanese on and kun readings are retained.
"""

import io
import unicodedata
import urllib.request
import zipfile
from pathlib import Path

URL = "https://www.unicode.org/Public/17.0.0/ucd/Unihan.zip"
OUT = Path(__file__).resolve().parents[1] / "src/library/search_unihan.inc"

with urllib.request.urlopen(URL, timeout=60) as response:
    archive = zipfile.ZipFile(io.BytesIO(response.read()))
lines = archive.read("Unihan_Readings.txt").decode("utf-8").splitlines()
rows = {}
fields = {"kMandarin": 0, "kJapaneseOn": 1, "kJapaneseKun": 2}
for line in lines:
    if not line.startswith("U+"):
        continue
    point, key, value = line.split("\t", 2)
    if key in fields:
        cp = int(point[2:], 16)
        reading = value.split()[0].split(".")[0].lower()
        reading = "".join(c for c in unicodedata.normalize("NFD", reading)
                          if unicodedata.category(c) != "Mn")
        if reading.isascii() and reading.isalpha() and len(reading) <= 12:
            rows.setdefault(cp, ["", "", ""])[fields[key]] = reading

with OUT.open("w", encoding="ascii", newline="\n") as output:
    output.write("/* Generated from Unicode 17.0 Unihan_Readings.txt; Unicode License v3. */\n")
    output.write("static const han_reading_t han_readings[] = {\n")
    for cp, (zh, on, kun) in sorted(rows.items()):
        if zh or on or kun:
            output.write(f'    {{0x{cp:X}, "{zh}", "{on}", "{kun}"}},\n')
    output.write("};\n")
print(f"{len(rows)} entries -> {OUT}")
