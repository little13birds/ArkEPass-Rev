# 复古模拟器（emulator）

四键电子通行证上的模拟器前台准备版：**物理键只操作屏幕虚拟手柄**，不把物理键直接映射为游戏按键。P0/P1 两个首轮核心 + **P2 实验分支的条件 GBA 适配**：

| 首轮项 | 平台 | 核心 | 文件 |
|---|---|---|---|
| P0 | Game Boy / Game Boy Color | [Gambatte](https://github.com/libretro/gambatte-libretro) | `/sd/roms/gb/*.gb`、`.gbc`、`.dmg` |
| P1 | NES / Famicom | [QuickNES](https://github.com/libretro/QuickNES_Core) | `/sd/roms/nes/*.nes` |
| P2（实验，待真板门槛） | Game Boy Advance | [gpSP](https://github.com/libretro/gpsp) ARMv5TE dynarec | `/sd/roms/gba/*.gba` |

只接受用户自备的合法 ROM。不内置商业 ROM、BIOS 或任天堂固件。**本版本已接入进程级固定 48kHz 立体声音频**（首次进入游戏时打开一次 PCM，切换 ROM/暂停不重新协商），不持久化存档，不支持即时存档/倒带/金手指/联机。

## 使用方法

启动器中的名称是「复古模拟器」。先用 `1/2` 选系统，`3` 进入 `/sd/roms/<系统目录>/`，再用 `1/2` 选 ROM、`3` 加载、`4` 返回系统列表。系统列表按 `4` 退出应用。

### 游戏中的虚拟手柄

屏幕上方是游戏画面，下方是 8 个可聚焦的虚拟键，焦点循环顺序固定为：

`↑ → ↓ ← B A SELECT START →（回 ↑）`；GBA 超集在此循环的 `A` 后插入肩键：`… B A L R SELECT START …`。

初始焦点是 `A`（若该平台没有 A，则取第一个可用键）。首轮 8 键布局保持原样；GBA 有独立的紧凑布局，把 `L/R` 画在游戏区下方顶部左右两枚药丸键，仍全部在 360×640 内。

| 物理键 | 游戏中（`PLAYING`） | 菜单 / 列表 |
|---|---|---|
| `1` | 焦点移到上一个虚拟键（长按连发；按住 `3` 时忽略） | 上一项 / 向上 |
| `2` | 焦点移到下一个虚拟键（长按连发；按住 `3` 时忽略） | 下一项 / 向下 |
| `3` | **按住 = 按下当前焦点对应的虚拟键**（持续保持电平）；松开 = 释放 | 确认/加载/打开菜单项 |
| `4` | 释放所有虚拟键、暂停核心、进入暂停菜单 | 取消 / 返回上一层 |

`3` 的虚拟键按住是连续电平（是否连发由游戏本身决定），不是前端的 400 ms 长按重复。**一次只允许按下一个虚拟键**：没有斜向，也不能同时按“方向 + A/B”。因此首期不承诺商业动作游戏可玩；合法开源/自制测试 ROM 与单键可操作内容才是本轮验证范围。

暂停菜单（进入时核心停止推进并释放全部输入）：`CONTINUE`、`RESTART`、`EXIT TO ROM LIST`、`EXIT EMULATOR`。`1/2` 选项，`3` 确认，`4` 关闭菜单回到游戏。

选择 ROM、确认菜单项时物理 `3` 仍按着；这些切换后必须先把 `3` 松开，才能按下虚拟键（`emu_pad_sync`，避免幽灵按键）。

### ROM 与错误

- 只扫描普通文件，不跟符号链接；扩展名不区分大小写；列表沿用 `epass_storage` 的稳定排序。单文件当前上限 32 MiB，过大/短读/打开失败会报错。
- 缺核心、核心拒绝 ROM、`/sd/roms/<sys>` 不存在或为空均有独立页面/提示；从错误页按 `3` 或 `4` 回到 ROM 列表。
- 文件名用 `epass_game` 的 5×7 ASCII 点阵显示；非 ASCII 字节显示为 `?`，过长截断并加 `...`。中文界面/中文字库不在本轮范围。

## 分层设计（复用与隔离）

```
物理四键 ──► epass_game (hal_input) ──► main.c 边沿/电平采集
                                             ▼
                                        app.c 状态机（系统/ROM/游戏/菜单/错误）
                                       ├─ pad.c       纯虚拟手柄逻辑，无平台/核心依赖
                                       ├─ roms.c      epass_storage 扫描的 ROM 列表封装
                                       ├─ ui.c/gfx.c  epass_game RGB565 绘制；5×7 字体
                                       └─ core.c      项目自己的 emu_core 边界 + libretro 桥
                                                        │ dlopen 同目录核心 .so
                                                        ├─ gambatte_libretro.so
                                                        └─ quicknes_libretro.so
```

- `pad.c`：只消费“上/下/确认按住/返回”的抽象意图，输出 `emu_button_t` 位掩码。`systems.h` 的按钮枚举是超集（含预留 `L/R`）；GB/GBC 与 NES 的描述符只启用前 8 个，循环时自动跳过 `L/R`。后续新增平台只加 `systems.c` 描述符与核心 `.so`，不改状态机。
- `core.c`：`emu_core_open/run/reset/close` 隐藏 libretro；`core.c` 把抽象虚拟键位按系统描述符映射为 RetroPad 位。核心只拿到位掩码，不认识 epass、物理键或界面。视频回调转成内部 RGB565 帧；**音频回调计数后丢弃**；首期不接音频输出、不写 SD 存档。
- `ui.c`：按返回的核心帧尺寸取最大整数倍居中到 320×288 游戏盒（Gambatte 160×144 → 2×；QuickNES 实测回调 240×224 → 1×，这是它默认裁掉 overscan 的结果）。不硬编码单一分辨率。静态 chrome 在 `app.c` 缓存为一份 RGB565，每帧只复制 chrome + 叠加动态游戏帧/按钮状态。
- `app.c`：任何进入 `PLAYING` 的路径都调用 `emu_pad_sync(..., confirm_down)` 阻断物理确认键的瞬时误触；进入菜单/重开/退出/错误时释放虚拟键并停止 `retro_run`。错误路径统一关闭半初始化核心。
- 复用主线：`epass_game`（RGB565 双缓冲/翻页、evdev 四键、逻辑坐标、5×7 字体）、`epass_storage`（`epass_files_scan`）、`epass_theme` 的颜色/长按节奏、`epass_game` 的 `game_platform_*` 接口。没有修改它们。

### 文件和安装布局

```
/app/emulator/             （或 SD 安装：/sd/app/emulator/）
  appconfig.json  icon.png  README.md  LICENSES.md  NOTICES.md
  emulator                  ARM 可执行文件
  gambatte_libretro.so      P0 核心，应用自带，不在 SD 可写区加载代码
  quicknes_libretro.so      P1 核心
  licenses/                 third_party 许可文本副本
```

核心必须和 `emulator` 在同一目录（`main.c` 从 `/proc/self/exe` 推导；找不到时可用 `--core-dir` 覆盖，仅供诊断/主机测试）。应用不接受来自 SD 卡的任意核心库。

## 构建

### 前置：主线 C++ 工具链

本应用的目标构建需要主线 Buildroot 内部工具链已经启用 C++（详见 `temp2/delivery/DELIVERY.md` 和主线的 `temp/cpp-toolchain-plan.md`）。要点：

- 继续使用同一套 `arm-buildroot-linux-musleabi`、GCC 8.4.0、soft-float；设置 `BR2_TOOLCHAIN_BUILDROOT_CXX=y`（同时选中 `BR2_INSTALL_LIBSTDCPP=y`）。
- 重新生成带 `libstdc++.so.6` 的 stock rootfs/SD/NAND；否则板上 `dlopen` 核心会失败。
- 顶层 `CMakeLists.txt` 的 `project(epass_applications C)` 需启用 CXX（见合入补丁）。`epass-applications/applications/CMakeLists.txt` 增加 `add_subdirectory(emulator)`。
- 三份核心/第三方源码均在 `third_party/` 固定快照，不改上游源码；构建规则全部在本目录 `CMakeLists.txt`。

### 真实目标（同步工作副本内验证过，GCC 8.4.0）

```bash
cmake -S applications/emulator -B build-emulator-arm \
      -DCMAKE_TOOLCHAIN_FILE="$HOST/share/buildroot/toolchainfile.cmake" \
      -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF
cmake --build build-emulator-arm --target emulator -j
cmake --install build-emulator-arm --strip --prefix dist
# 得到 dist/emulator/{emulator,gambatte_libretro.so,quicknes_libretro.so,...}
```

（顶层构建时直接配置 `epass-applications`，`--target emulator` 会因 `add_dependencies` 同时构建两个核心。）

### 只跑主机测试（不需要 DRM/epass_game 目标）

```bash
cmake -S applications/emulator -B build-emulator-host \
      -DCMAKE_BUILD_TYPE=Release -DEMULATOR_HOST_TESTS_ONLY=ON -DBUILD_TESTING=ON
cmake --build build-emulator-host -j
ctest --test-dir build-emulator-host --output-on-failure
```

主机测试会真实 `dlopen` 构建出的 `gambatte_libretro.so` / `quicknes_libretro.so`，加载 `tests/fixtures/` 的 `dmg-acid2.gb` 与自写 `minimal.nes`，不接触 SD 卡或设备 DRM。`EMULATOR_SNAPSHOT_DIR` 设置后可输出 PPM UI 快照；`EMULATOR_FRAME_DUMP_DIR` 输出核心原始帧。

## 测试

| 测试目标 | 覆盖 |
|---|---|
| `emulator_pad_test` | 焦点循环（跳过 L/R）、按住/松开、忽略移动、失焦释放、sync 防重入、GBA 十键超集 |
| `emulator_roms_test` | 临时目录扫描、稳定排序、扩展名大小写、隐藏文件/符号链接/目录、路径拼接错误 |
| `emulator_ui_test` | 系统/ROM 列表空/满/滚动/损坏目录、文本裁剪/非 ASCII 替换、虚拟手柄焦点/按下颜色、整数 2×/1× 合成、暂停/错误页、snapshot |
| `emulator_core_test` | 真实两核心：加载/宽高/fps/像素格式/音频计数/错误路径/映射；GB `dmg-acid2`；NES `minimal.nes` 的 A 键灰度响应验证；ARM 构建另测 gpSP + `hello.gba`（240×160、2 色、A/B/L/R/START/SELECT 映射，180 帧） |
| `emulator_app_test` | 完整状态机：系统→ROM→加载→运行→虚拟键→菜单→重开→退出列表→NES→退出应用；暂停时不推进核心；错误/空 ROM 路径；合成真实帧的 UI 快照 |

`dmg-acid2.gb` 来自 [mattcurrie/dmg-acid2](https://github.com/mattcurrie/dmg-acid2)，MIT，完整许可见 `tests/fixtures/DMG-ACID2-LICENSE`。`minimal.nes` 是 `tests/fixtures/generate_minimal_nes.py` 生成的原创 6502 小测试 ROM（非商业、无第三方资产），仅验证核心加载/视频/输入链路。正式打包不安装 `tests/`，也不内置任何 ROM 到设备。

可选的主机吞吐探针：`build-emulator-host/emulator_bench_test [frames]`（不在默认 CTest 内）。它只测 x86 构建机的核心吞吐，用来观察回调/桥接开销，**不能当作 F1C200s 实板性能**。

## 已知限制 / 本轮未做

- **P2 条件分支**：本目录 `third_party/gpsp` 已接入 gpSP（仅 ARM 目标构建，**需要真实 Buildroot C++ 工具链**），GBA 描述符、L/R UI 与测试只在 `temp2/p2/` 增量准备中；**真板性能门槛未测**，未并入 P0/P1 的冻结交付 `temp2/delivery/`。SMS/GG 等仍未实现。
- gpSP 的 ROM 加载使用 libretro `need_fullpath` 路径（核心自己按路径打开）；core.c 已支持该模式，不额外保留一份整 ROM 副本，单文件上限提高到 32 MiB（P0/P1 同样沿用上限常量，但实际合法 ROM 远小于此）。
- 无声、无持久化电池存档/RTC 存档、无即时存档、无倒带/快进/金手指/倍速/截图。
- 5×7 ASCII 点阵，没有中文 UI；仅 `360x640`（appconfig 如实只列该分辨率）。
- 未在真实 F1C200s 板上跑性能或实板 UI；ARM 验证使用同一 Buildroot GCC 8.4 工具链产出，但 QEMU 不能替代实板性能。真实板验收和帧率/CPU/RSS 记录待主 agent 合入后的 S1。
- 没有 wasm 目标；本应用依赖 Linux `dlopen` 原生核心，其他 C 应用的 wasm 不受影响。
- 许可路线需项目维护者确认：Gambatte 是 GPL-2.0-only；gpSP 源文件头为 GPL-2.0-or-later；新的模拟器可执行文件若链接 GPLv3-only 代码会有组合许可问题，详见 `LICENSES.md`。

后续方向（GBA、方向锁存、体感接方向、音频、存档）在 `temp2/IMPLEMENTATION-PLAN.md` 与任务交付文档中。


## 音频输出（2026-12-23 实施）

- 输出契约固定为 **48000Hz / 2ch / S16_LE**，TinyALSA 设备 `Passport-TAC5242`。应用第一次成功进入游戏时执行一次 `epass_audio_acquire()` + `pcm_open`；之后整个应用进程复用同一个 PCM，切换 ROM、暂停、继续、RESTART 都不重开或重协商。退出应用时按 `停 writer → join → pcm_close → epass_audio_release` 清理。
- QuickNES 通过 `GET_TARGET_SAMPLE_RATE=48000` 直接输出48k，不重采样；Gambatte（原生10/16/32/64k路径中的32k/可选64k）与 gpSP（默认64k）用纯整数 Q20 线性插值转到48k，不调用软浮点、不引入新解码库/共享库。
- 核心回调只向有界 ring 推样本，不写设备、不等待。一个普通优先级 writer pthread 从 ring 取512帧块写 ALSA，EPIPE/EBADFD/ESTRPIPE 时 `pcm_prepare` 最多重试3次；ring满时丢弃新样本并计数，ring空时补零。暂停菜单期间 writer 继续写零样本以保持 I2S 时钟连续、避免重开 PCM 带来的时钟瞬态。
- 声卡被音乐/录音占用或 open 失败时自动静音继续游戏；下次进入游戏可以再尝试，不进入错误页。不修改 `epass_audio_focus.h`、内核驱动、设备树或固件打包。
