# crengine-ng vendored copy

Upstream: https://gitlab.com/coolreader-ng/crengine-ng
Version: 0.9.15
Commit: `054956e710a0bfe7e348b0e9e29eb9bdcea2db13` (2026-12-21)

Licence: GPL-2.0-or-later (see `LICENSE`; the project's firmware NOTICE carries
the attribution and source availability statement).

Local change relative to upstream: the top-level `CMakeLists.txt` uses
`CMAKE_CURRENT_SOURCE_DIR` / `CMAKE_CURRENT_BINARY_DIR` so the project can be
added from `applications/ebook_reader/CMakeLists.txt` with `add_subdirectory`.
All crengine-ng build options (static library, FreeType/PNG/JPEG/zlib only,
2 MiB document buffer, no optional text-shaping/compression/script modules)
are pinned by `applications/ebook_reader/CMakeLists.txt`; they are not changed
in this vendored tree.
