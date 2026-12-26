# ArkEPass v0.6 改版项目（`passport_prj`）

改版作者 littlebird · [ArkEPass-Rev Fork](https://github.com/little13birds/ArkEPass-Rev)
· Original [Rhodes E-Pass](https://github.com/rhodesepass) · [来源和许可](firmware/rootfs-overlay/NOTICE.md)

本项目在官方 ArkEPass v0.6 硬件上保留 F1C200S、360×640 显示和媒体播放，并增加
LSM6DS3TR-C 六轴 IMU、TAC5242 音频 Codec、板载驻极体麦克风和 3.5 mm 耳机输出。
默认面向 `360p` 机种（`Rev1/Rev2` 共用源码，通过 `--rev rev1|rev2` 选择板型；详见
[hardware/board-revisions.json](hardware/board-revisions.json)）。

## 内置应用总表（自动生成，勿手改）

<!-- BEGIN_APP_TABLE -->
| 应用 | 目录 / 可执行文件 | 版本 | 简介 |
| --- | --- | --- | --- |
| 姿态工具 | `imu_cube-v11` | `v11` | 姿态立方体、水平仪、倾角仪与传感器数据。 |
| 壁纸管理 | `wallpaper_3d-v7` | `v7` | 统一管理视差与视频壁纸，支持预览、设为桌面与灵敏度/回正设置。 |
| 音乐播放器 | `sonix_music-v23` | `v23` | 曲库分类、拼音/罗马音搜索、CUE 分轨、封面歌词、AB 循环与后台播放。 |
| 视频播放器 | `video_player-v13` | `v13` | 播放 SD 卡 MP4 视频，支持 AAC 音频、SRT 外挂字幕、断点续播与详情查看。 |
| 录音机 | `recorder-v19` | `v19` | 麦克风录音、实时波形、时间标记、试听与文件详情/重命名管理。 |
| 电子书阅读器 | `ebook_reader-v2` | `v2` | 本地书库、EPUB / TXT 阅读、目录、书签、原图查看、进度编辑与异步版式。 |
| 图片查看器 | `image_viewer-v2` | `v2` | 独立目录浏览与多格式图片查看器（JPG/PNG/BMP/GIF），支持 IMU 十字光标与缩放… |
| 复古模拟器 | `emulator-v3` | `v3` | 四键虚拟手柄操作 GB/GBC、NES 与 GBA（实验），支持 48kHz 音频与音量设置。 |
| 快速上手 | `quick_start-v2` | `v2` | 分层上手手册：基础操作、设备自检、全部内置应用指南与常见问题。 |
<!-- END_APP_TABLE -->

> 上表由 `python scripts/passport.py docs` 直接从 `apps/applications/*/appconfig.json` 生成，并通过 `lint` 门禁校验一致性。

## 工程结构与单一真相源

- `manifest.json`：锁定构建机、SDK、应用列表与嵌套 Git 仓库分支/提交。
- `apps/`：应用源码独立 Git 仓库（分支 `arkepass-rev`，`quick_start` 仅追踪 `shots/360/`，构建期自动派生 `180/`）。
- `launcher/`：启动器源码独立 Git 仓库（`upstream-da86dacb` → `arkepass-rev`，彻底取代旧版 `17` 个 `prts-*.patch`）。
- `firmware/`：板级驱动源码、rootfs overlay、构建辅助脚本与 `ubinize-rootfs.cfg`。
- `hardware/`：Rev1/Rev2 引脚定义、PCB 与校验和。
- `tools/`：Windows 便携模拟器 `passport_sim/`、烧录器 `epass_flasher_V2/`、`dtc-win/`、`wp/`（仅保留脚本与静态资产）。
- `fixtures/qemu_sd/`：QEMU 测试 SD 卡夹具（已合并旧版 `dist/sd` 与 `shot_sd` 全部独有样本，`.gitignore`）。
- `out/`：所有构建缓存、`staging/`、NAND/QEMU 镜像、截图与烧录日志（`.gitignore`，可随时清空重建）。

## 常用命令

```bash
python scripts/passport.py status              # 查看所有仓库分支/提交/脏状态
python scripts/passport.py lint                # 教程缺图/废图/标题宽度 + PROJECT.md 表校验
python scripts/passport.py build --rev rev1 --pull   # 校验 -> Git bundle 同步 -> 统一 staging 打包 NAND + QEMU -> 拉回校验
python scripts/passport.py sim-build           # 编译 Windows 模拟器并运行 CTest
python scripts/passport.py flash --rev rev1    # 显式 --erase-data 烧录（校验 board_rev，日志写入 out/logs/flash/）
python scripts/passport.py verify              # 校验工作区与所有本地镜像 SHA256SUMS
```

## 文档入口

| 文档 | 内容 |
| --- | --- |
| [DOCS.md](DOCS.md) | 文档职责索引与自动化校验说明 |
| [handoff/README.md](handoff/README.md) | 当前分支、提交、最新镜像与实板验收项 |
| [firmware/README.md](firmware/README.md) | 固件构建、统一打包与烧录规范 |
| [hardware/board-revisions.json](hardware/board-revisions.json) | Rev1/Rev2 引脚、ADC 与 PA0/PA1 配置 |
| [firmware/rootfs-overlay/NOTICE.md](firmware/rootfs-overlay/NOTICE.md) | 来源与许可证 |
