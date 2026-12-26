# ArkEPass-Rev（ArkEPass v0.6 改版）

改版作者 littlebird · Original [Rhodes E-Pass](https://github.com/rhodesepass) · 基线 `a3.0-rc2`

本项目基于官方 ArkEPass v0.6（F1C200S、360×640 屏）扩展了 **LSM6DS3TR-C 六轴 IMU**、**TAC5242 音频 Codec**、板载驻极体麦克风与 3.5 mm 耳机输出，并配套重写/打磨了全部内置应用、桌面启动器与 Windows QEMU 3D 模拟器。

## 三仓标准结构

所有仓库均**完整保留作者原版无修改分支**，改版代码统一位于 **`arkepass-rev`** 分支：

| 仓库 | 原版无修改分支 / 标签 | 改版分支 | 内容 |
| --- | --- | --- | --- |
| **[little13birds/ArkEPass-Rev](https://github.com/little13birds/ArkEPass-Rev)**（本仓） | `master` / `tag: a3.0-rc2` | `arkepass-rev` | `passport/`（统一构建 CLI、固件驱动与 overlay、QEMU 模拟器源码、壁纸脚本、文档）+ `hardware/`（`rev1` / `rev2` PCB、BOM、iBOM、板型定义） |
| **[little13birds/epass-applications](https://github.com/little13birds/epass-applications)** | `master` | `arkepass-rev` | 全部内置应用源码（`sonix_music-v23`、`video_player-v13`、`recorder-v19`、`ebook_reader-v2`、`image_viewer-v2`、`emulator-v3`、`imu_cube-v11`、`wallpaper_3d-v7`、`quick_start-v2`） |
| **[little13birds/drm_app_neo](https://github.com/little13birds/drm_app_neo)** | `main`（改版基线 `da86dac`） | `arkepass-rev` | 桌面启动器 `app_360` / `app_720`（独立 Git 分支，彻底取代旧版 `17` 个 `prts-*.patch`） |

> 历史快照分支 `passport-rc2`（`becd139`）原样保留供回溯，不再更新。

## 快速说明

- 主控说明与目录索引：[passport/PROJECT.md](passport/PROJECT.md) · [passport/DOCS.md](passport/DOCS.md)
- 固件构建与烧录规范（统一 `--erase-data`）：[passport/firmware/README.md](passport/firmware/README.md)
- 硬件板型配置（`rev1` 飞线 PA2 vs `rev2` 正常装配 PA0）：[hardware/board-revisions.json](hardware/board-revisions.json) · [hardware/README.md](hardware/README.md)
- 来源、上游致谢与许可证：[UPSTREAM.md](UPSTREAM.md) · [passport/firmware/rootfs-overlay/NOTICE.md](passport/firmware/rootfs-overlay/NOTICE.md)

## 本地工作区拉取方式

```bash
git clone -b arkepass-rev https://github.com/little13birds/ArkEPass-Rev.git
git clone -b arkepass-rev https://github.com/little13birds/epass-applications.git ArkEPass-Rev/passport/apps
git clone -b arkepass-rev https://github.com/little13birds/drm_app_neo.git ArkEPass-Rev/passport/launcher
```

配置本地 `manifest.local.json`（已 `.gitignore`）指向你的 Linux Buildroot SDK 构建机后，即可通过 `python scripts/passport.py build --rev rev1 --pull` 执行统一构建（`staging/` 同源生成硬件 NAND 镜像与 QEMU rootfs）。
