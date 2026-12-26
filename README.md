# ArkEPass-Rev（ArkEPass v0.6 改版）

改版作者 littlebird · Original [Rhodes E-Pass](https://github.com/rhodesepass) · 基线 `a3.0-rc2`

本项目基于官方 ArkEPass v0.6（F1C200S、360×640 屏）扩展了 **LSM6DS3TR-C 六轴 IMU**、**TAC5242 音频 Codec**、板载驻极体麦克风与 3.5 mm 耳机输出，并配套重写/打磨了全部 9 个内置应用、桌面启动器与 Windows QEMU 3D 模拟器。

## 三仓标准结构

三个仓库均已将默认分支设为 **`arkepass-rev`**（点开仓库即改版主线）；**所有作者原版无修改分支/标签均完整保留未动**：

| 仓库 | 默认分支（改版主线） | 作者原版无修改分支 / 标签 | 说明 |
| --- | --- | --- | --- |
| **[little13birds/ArkEPass-Rev](https://github.com/little13birds/ArkEPass-Rev)**（本仓） | `arkepass-rev` | [`master`](https://github.com/little13birds/ArkEPass-Rev/tree/master)（`5d26cf5`） / [`a3.0-rc2`](https://github.com/little13birds/ArkEPass-Rev/tree/a3.0-rc2)（`2253465`） | `passport/`（统一构建 CLI、固件驱动与 overlay、QEMU 模拟器源码、壁纸脚本、文档）+ `hardware/`（`rev1` / `rev2` PCB、BOM、iBOM、板型定义）；另保留旧快照 `passport-rc2`（`becd139`） |
| **[little13birds/epass-applications](https://github.com/little13birds/epass-applications)** | `arkepass-rev`（`37ff325`） | [`master`](https://github.com/little13birds/epass-applications/tree/master)（`b81e529`） | 9 个内置应用源码（`sonix_music-v23`、`video_player-v13`、`recorder-v19`、`ebook_reader-v2`、`image_viewer-v2`、`emulator-v3`、`imu_cube-v11`、`wallpaper_3d-v7`、`quick_start-v2`）与公共库 |
| **[little13birds/drm_app_neo](https://github.com/little13birds/drm_app_neo)** | `arkepass-rev`（`653330d`，基于 `da86dac`） | [`main`](https://github.com/little13birds/drm_app_neo/tree/main)（`64d3bf9`） | 桌面启动器 `app_360` / `app_720`（独立 Git 分支，彻底取代旧版 `17` 个 `prts-*.patch`） |

## 硬件版本与烧录提示

- **Rev1 飞线样机**：需先拆除 R1，电池分压节点改接 `PA2 / ADC2`，`PA1` 输出 Codec `FSYNC / DA_LRCK`。
- **Rev2 正常装配**：无需飞线（电池保持 `PA0 / ADC0`）。
- **NAND 烧录**：Rev1 / Rev2 统一显式传入 `--erase-data`（清空板载数据分区与旧 OverlayFS 副本，不影响 SD 卡）；烧录前先核对 `release-manifest.json` 中的 `board_rev`。

## 快速开始（三仓工作区）

```bash
git clone https://github.com/little13birds/ArkEPass-Rev.git
git clone https://github.com/little13birds/epass-applications.git ArkEPass-Rev/passport/apps
git clone https://github.com/little13birds/drm_app_neo.git ArkEPass-Rev/passport/launcher
```

三个仓库默认均检出 `arkepass-rev`。在 `ArkEPass-Rev/passport/` 下创建 `manifest.local.json`（已 `.gitignore`）填入你的 Linux 构建机 SSH 与目录后即可一键执行：

```bash
python scripts/passport.py status                    # 查看全部仓库提交与脏状态
python scripts/passport.py lint                      # 教程 77 张截图引用/宽度 + 应用表一致性校验
python scripts/passport.py build --rev rev1 --pull   # 统一 staging/ -> NAND + QEMU + manifest 校验
python scripts/passport.py sim-build                 # 编译 Windows QEMU 3D 模拟器并运行 CTest
python scripts/passport.py flash --rev rev1          # --erase-data 安全烧录（日志写入 out/logs/flash/）
```

## 文档入口

- 主控说明与 9 应用总表：[passport/PROJECT.md](passport/PROJECT.md) · [passport/DOCS.md](passport/DOCS.md)
- 当前交接与实板待测项：[passport/handoff/README.md](passport/handoff/README.md)
- 固件构建与打包规范：[passport/firmware/README.md](passport/firmware/README.md)
- 硬件板型与 PCB：[hardware/board-revisions.json](hardware/board-revisions.json) · [hardware/README.md](hardware/README.md)
- 上游致谢与许可：[UPSTREAM.md](UPSTREAM.md) · [passport/firmware/rootfs-overlay/NOTICE.md](passport/firmware/rootfs-overlay/NOTICE.md)

## 当前状态与待实板核对

- 字体双路径：`/sd/resources/fonts/`（支持 `fonts.ini` 与全字库覆盖）→ `/usr/share/fonts/epass/`（含 `★☆♪♫` 的 `8,364` 码点默认字体，已移除重复 `sonix_music/font.otf`，`rootfs_ubi.img` 降至 `166/224 PEBs`）。
- `quick_start-v2` 仅追踪 `shots/360/`（`77` 张源图），构建/打包阶段自动派生 `180/` 缩略图。
- `video_player-v13` 播放中 `90° / 270°` UI/字幕动态旋转需在真板结合 `cedrus-rotate` 进一步核对方向一致性。
- `quick_start-v2` 的 `video_player:intro` 第 1 页最末行 `短按 KEY_4` 在竖屏下略有裁切，待微调排版。
