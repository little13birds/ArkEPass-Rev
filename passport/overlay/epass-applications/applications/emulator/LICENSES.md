# 许可与来源

本目录的**应用胶水代码**（`src/`、`tests/`、`CMakeLists.txt`、文档等）为本项目新增代码；其对外发布许可由项目维护者确定。需要特别留意：`gambatte_libretro.so` 的核心源码为 GPL-2.0-only，若把本应用作为与它链接/组合的单一作品分发，则整体应满足 GPL-2.0 的兼容条款；不要把 GPLv3-only 的 Sonix/桌面代码直接链入本应用。请主 agent/维护者按项目发布策略确认（也可改选 SameBoy/Gearboy 等许可兼容的 GB/GBC 核心）。

## 随应用构建并安装的第三方核心

| 组件 | 用途 | 来源（固定快照） | 许可 | 许可文件 |
|---|---|---|---|---|
| Gambatte libretro (`gambatte_libretro.so`) | P0 GB/GBC | [libretro/gambatte-libretro](https://github.com/libretro/gambatte-libretro) `c0d68b5558324305da54bd5d1a31af66c4b0bf5a` | **GPL-2.0-only**（源码头与 core-info 一致） | `third_party/gambatte-libretro/COPYING` |
| QuickNES libretro (`quicknes_libretro.so`) | P1 NES | [libretro/QuickNES_Core](https://github.com/libretro/QuickNES_Core) `26bb785c9deddb66a17717b21bb4e328f03ade32` | 核心 `nes_emu` 各源码头：**LGPL-2.1-or-later**；仓库另有顶层 `LICENSE`（GPLv2 文本）与 libretro 元数据 LGPLv2.1+；集成时逐文件保留声明 | `third_party/QuickNES_Core/LICENSE`、`third_party/QuickNES_Core/COPYING.LESSER`（补齐的 LGPL-2.1 全文，非上游修改） |
| gpSP libretro (`gpsp_libretro.so`) | P2 实验 GBA（ARM-only 构建） | [libretro/gpsp](https://github.com/libretro/gpsp) `6d362f608b1ea758062c8a0720f921946229ecf6` | **GPL-2.0-or-later**（源文件头；随仓库 COPYING 为 GPLv2 文本）；使用随源码提供的开源 GBA BIOS 替代（`bios/open_gba_bios.bin`），不要求任天堂 BIOS | `third_party/gpsp/COPYING` |

两份核心源码取自上游固定 commit 的浅快照，放入 `third_party/` 时仅去掉了 `.git`；没有改上游源文件（QuickNES 只新增 GNU LGPL-2.1 全文 `COPYING.LESSER` 以便分发）。构建标志（例如 Gambatte 的 `VIDEO_RGB565`、`HAVE_NO_LANGEXTRA`，QuickNES 的 ARMv5TE 友好标志）只写在本目录 `CMakeLists.txt`。详细来源、commit、文件说明见随应用安装的 `third_party/NOTICES.md`（安装名 `NOTICES.md`）。

## 复用的主线组件（不随本目录重新分发）

- `applications/common/epass_game`、`hal/`、`applications/common/epass_storage`、`applications/common/epass_nav/epass_theme.h`：来自主线应用仓库，原有许可/声明不变。本应用只 include/链接它们，没有修改。
- Buildroot 内部工具链、musl、libdrm、GCC/libstdc++ 等：按主线与 Buildroot 原有许可；启用 CXX 后随 rootfs 提供 `libstdc++.so.6` 等运行库。

## 测试夹具（不随 `cmake --install` 安装到设备）

- `tests/fixtures/dmg-acid2.gb`：Matt Currie 的 dmg-acid2，**MIT**；许可全文见 `tests/fixtures/DMG-ACID2-LICENSE`。取自 Peanut-GB 的公开测试快照用于本地检查 DMG PPU 渲染。
- `tests/fixtures/hello.gba`：Julian Smolka 的 [gba-tests](https://github.com/jsmolka/gba-tests) 的 `ppu/hello.gba`，**MIT**，许可见 `tests/fixtures/GBA-TESTS-LICENSE`。用于 gpSP 的加载/画面烟雾测试。
- `tests/fixtures/minimal.nes`：由 `tests/fixtures/generate_minimal_nes.py` 生成的原创 6502 测试 ROM，无第三方代码/素材；可随测试自由使用。
- `tests/fixtures/generate_minimal_nes.py`：本项目新增测试工具脚本。

## ROM 声明

用户运行的商业/自制 ROM 的版权归其各自权利人；本项目不提供、不下载、不内置任何 ROM。README 与 UI 提示仅接受合法 ROM。
