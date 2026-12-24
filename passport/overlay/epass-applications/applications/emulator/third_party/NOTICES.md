# Third-party source notices

These source snapshots are vendored verbatim from upstream release commits for
reproducible, offline ARM builds of the emulator app. `.git` metadata is not
included. The app's `CMakeLists.txt` supplies its own build flags; upstream
source files are not edited here.

## Gambatte libretro — `gambatte-libretro/`

- Upstream: https://github.com/libretro/gambatte-libretro
- Pinned commit: `c0d68b5558324305da54bd5d1a31af66c4b0bf5a` (2026-12-18)
- License: GPL-2.0-only; see `gambatte-libretro/COPYING` and source headers.
- Built as `gambatte_libretro.so` from `libgambatte/src`, `libgambatte/libretro`
  and the needed `libgambatte/libretro-common` files. Our flags include
  `VIDEO_RGB565`, `HAVE_NO_LANGEXTRA`, `HAVE_STDINT_H`, `HAVE_INTTYPES_H`,
  `CC_RESAMPLER_NO_HIGHPASS`; network link-cable mode is not built.
- No upstream files changed.

## QuickNES libretro — `QuickNES_Core/`

- Upstream: https://github.com/libretro/QuickNES_Core
- Pinned commit: `26bb785c9deddb66a17717b21bb4e328f03ade32` (2026-07-06)
- The `nes_emu` source headers state LGPL-2.1-or-later. The repository also
  carries a top-level GPLv2 `LICENSE` and its libretro metadata says LGPLv2.1+.
  Review per-file notices when redistributing. `COPYING.LESSER` is the GNU
  LGPL-2.1 text added here for completeness; it is not an upstream source edit.
- Built as `quicknes_libretro.so` from the `Makefile.common` source list with
  `__LIBRETRO__`, `NO_UNALIGNED_ACCESS`, `HAVE_NO_LANGEXTRA`, and
  `-fno-exceptions -fno-rtti -fomit-frame-pointer -ffast-math`. These mirror the
  upstream ARMv5TE/ARM926 "miyoo" target as far as the shared frontend needs.
- No upstream files changed.

## gpSP libretro — `gpsp/` (P2 experimental, ARM-only target)

- Upstream: https://github.com/libretro/gpsp
- Pinned commit: `6d362f608b1ea758062c8a0720f921946229ecf6` (2026-12-14)
- License: GPL-2.0-or-later in source headers; COPYING is the GPLv2 text.
- Built as `gpsp_libretro.so` with ARMv5TE dynarec flags mirroring upstream's
  Miyoo target: `HAVE_DYNAREC ARM_ARCH MMAP_JIT_CACHE SMALL_TRANSLATION_CACHE`,
  `-march=armv5te -mtune=arm926ej-s`, plus bundled `bios/open_gba_bios.bin`
  (open-source replacement BIOS; no Nintendo BIOS needed). The core is only
  added to the build for ARM cross compilers; host x86 tests exercise the GBA
  descriptor/UI/pad but do not load the ARM-only dynarec core.
- No upstream files changed.
