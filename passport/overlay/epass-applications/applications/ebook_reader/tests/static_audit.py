#!/usr/bin/env python3
"""Cheap self-contained invariants for ebook_reader. It is NOT a compiler."""
from __future__ import annotations

import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
errors = []
checks = []


def check(cond, message):
    (checks if cond else errors).append(message)


sources = sorted((ROOT / "src").rglob("*.[ch]"))
ui = (ROOT / "src/ui/ui.c").read_text(encoding="utf-8")
state = (ROOT / "src/state.c").read_text(encoding="utf-8")
state_h = (ROOT / "src/state.h").read_text(encoding="utf-8")
engine = (ROOT / "src/engine/engine.h").read_text(encoding="utf-8")
appconfig = json.loads((ROOT / "appconfig.json").read_text(encoding="utf-8"))
cmake = (ROOT / "CMakeLists.txt").read_text(encoding="utf-8")

for path in sources:
    s = path.read_text(encoding="utf-8")
    # Strip comments/strings for a crude delimiter count (not a C parser).
    clean = re.sub(r"/\*.*?\*/|//[^\n]*|\"(?:\\.|[^\"\\])*\"|'(?:\\.|[^'\\])*'", "", s, flags=re.S)
    check(clean.count("{") == clean.count("}"), f"braces balanced: {path.name}")
    check(clean.count("(") == clean.count(")"), f"parentheses balanced: {path.name}")

check(appconfig["type"] == "fg", "appconfig uses the library (fg) entry")
check(set(appconfig["extensions"]) == {".epub", ".txt"}, "only standard epub/txt associations")
check(appconfig["executable"]["file"] == "ebook_reader-v2", "versioned executable name")
check('OUTPUT_NAME "ebook_reader-v2"' in cmake, "CMake output matches appconfig")
check("epass_reader-v2" not in cmake, "no typo in install destination")
check("epass_nav" in cmake and "epass_storage" in cmake, "shared UI/storage components linked")
check("epass_catalog" in cmake, "shared catalog is linked")
check('option(EBOOK_USE_MOCK_ENGINE "Use the in-memory UI preview engine (not for release)" OFF)' in cmake,
      "mock preview engine is opt-in and off by default")
check((ROOT / "src/engine/engine_crengine.cpp").is_file(), "production engine adapter exists")
check((ROOT / "vendor/crengine-ng/CMakeLists.txt").is_file(), "crengine-ng vendor is present")
check("epass_replace_file" in state, "state uses epass_replace_file")
for fn in ("ebook_prefs_save", "ebook_recent_save", "ebook_progress_save"):
    start = state.index(f"bool {fn}")
    end = state.index("\n}\n", start)
    check("epass_replace_file" in state[start:end], f"{fn} atomically replaces")

check("fopen(EBOOK_PREFS_FILE, \"rb\")" in state, "prefs opened read-only")
check("fopen(EBOOK_RECENT_FILE, \"rb\")" in state, "recent opened read-only")
check("fopen(state_path, \"rb\")" in state, "progress opened read-only")

# The UI must not parse any container formats or include parser headers.
for forbidden in ("zip_reader", "epub.h", "miniz", "libxml", "expat", "crengine"):
    check(forbidden not in ui.lower(), f"UI has no parser dependency: {forbidden}")

# Interface/callback names used by the mock and UI should exist in engine.h.
for symbol in ("ebook_engine_render_page", "ebook_engine_go_to_location",
               "ebook_engine_get_location", "ebook_engine_describe_current",
               "ebook_engine_go_to_toc", "ebook_engine_set_style"):
    check(symbol in engine, f"engine ABI declares {symbol}")
    check(symbol in (ROOT / "src/engine/engine_mock.c").read_text(encoding="utf-8"),
          f"mock implements {symbol}")

# State header sizes and engine token sizes are compatible.
loc_state = int(re.search(r"#define EBOOK_LOCATION_MAX (\d+)", state_h).group(1))
loc_engine = int(re.search(r"#define EBOOK_ENGINE_LOCATION_MAX (\d+)", engine).group(1))
check(loc_state == loc_engine, "state and engine location buffers are the same size")

# Key elements of the loading placeholder must actually be wired.
for token in ("reader_begin_loading", "reader_poll_ready", "page_pending",
              "render_worker_stop", "render_request(", "render_done_result"):
    check(token in ui, f"UI contains async page-loading symbol: {token}")
check("lv_image_set_src(ui->reader_image, &ui->page_dsc[next])" in ui,
      "completed page buffer swaps in place")
check("hide(ui->placeholder, false)" in ui and "hide(ui->reader_image, true)" in ui,
      "placeholder is shown while the page image is hidden")
check("lv_image_cache_drop" in ui, "LVGL image cache is dropped on page replacement")

# No real user books or generated absolute Windows paths should be referenced by C code.
for path in sources:
    text = path.read_text(encoding="utf-8")
    check("G:\\ebook" not in text and "G:/ebook" not in text, f"no sample path embedded: {path.name}")
    check("passport_prj" not in text, f"no workspace absolute path embedded: {path.name}")

print(f"PASS checks: {len(checks)}")
if errors:
    print("FAILED:")
    for e in errors:
        print(" -", e)
    sys.exit(1)
print("static audit passed (not a compilation check)")
