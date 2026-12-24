# ArkEPass-Rev · 电子通行证改版

**改版作者：littlebird** · [ArkEPass-Rev Fork](https://github.com/little13birds/ArkEPass-Rev)  
**Original：[Rhodes E-Pass](https://github.com/rhodesepass)**（白银、伊卡洛斯sama、薄云及贡献者）

给 Rhodes E-Pass 加上耳机、麦克风和六轴姿态传感器。用机身上的四个按键就能搜歌、看带字幕的视频、录音，再转动通行证，让壁纸跟着视角移动。

**[选择 PCB 与 BOM](hardware/README.md) · [编译固件](passport/README.md) · [浏览应用源码](passport/overlay/epass-applications/applications/)**

## 板上能做什么

| | 应用 | 功能 |
|:---:|---|---|
| <img src="passport/overlay/epass-applications/applications/sonix_music/icon.png" width="44" height="44" alt=""> | [音乐播放器](passport/overlay/epass-applications/applications/sonix_music/) | 曲库与收藏、拼音和罗马音搜索、歌词、AB 循环 |
| <img src="passport/overlay/epass-applications/applications/video_player/icon.png" width="44" height="44" alt=""> | [视频播放器](passport/overlay/epass-applications/applications/video_player/) | 硬件解码、最近播放、断点续播、外挂 SRT 字幕 |
| <img src="passport/overlay/epass-applications/applications/recorder/icon.png" width="44" height="44" alt=""> | [录音机](passport/overlay/epass-applications/applications/recorder/) | 实时波形、预录、定时分段、WAV 保存与试听 |
| <img src="passport/overlay/epass-applications/applications/imu_cube/icon.png" width="44" height="44" alt=""> | [姿态工具](passport/overlay/epass-applications/applications/imu_cube/) | 转动设备观察三轴姿态，查看传感器数据与校准 |
| <img src="passport/overlay/epass-applications/applications/wallpaper_3d/icon.png" width="44" height="44" alt=""> | [壁纸管理](passport/overlay/epass-applications/applications/wallpaper_3d/) | 统一管理视差与视频壁纸，支持预览与桌面应用 |
| <img src="passport/overlay/epass-applications/applications/ebook_reader/icon.png" width="44" height="44" alt=""> | [电子书阅读器](passport/overlay/epass-applications/applications/ebook_reader/) | crengine-ng 排版、书架与书签、进度编辑与插图查看 |
| <img src="passport/overlay/epass-applications/applications/emulator/icon.png" width="44" height="44" alt=""> | [复古模拟器](passport/overlay/epass-applications/applications/emulator/) | GB/GBC、NES、GBA 模拟运行，48 kHz 音频输出与存档 |

在列表里按 **1 / 2** 移动，**3** 确认，**4** 返回。把歌曲放在 `/sd/music/`，视频放在 `/sd/video/`，电子书放在 `/sd/ebook/`，ROM 放在 `/sd/roms/`。同名的 `demo.mp4` 和 `demo.srt` 放到一起即可加载字幕。录音保存在 `/sd/recordings/`。

## 选哪一版板子

两版都基于 Rhodes E-Pass v0.6 的 0603 设计，使用 F1C200S、360 × 640 HSD 屏幕配置、TAC5242 音频编解码器和 LSM6DS3TR-C 六轴传感器。应用源码共用，构建时按 PCB 选择 `rev`。

| 手上的硬件 | 工程与物料 | 固件参数 | 电池采样 |
|---|---|---|---|
| **rev2 · 新制板推荐** | [PCB 工程](hardware/rev2/) · [设计 BOM](hardware/rev2/BOM.csv) | `--rev rev2` | PA0 / ADC0 |
| rev1 · 已返修首板 | [PCB 工程与实购交互 BOM](hardware/rev1/) · [设计 BOM](hardware/rev1/BOM.csv) | `--rev rev1` | PA2 / ADC2 |

> **rev1 需要先返修。** 首板的电池采样占用了音频时钟引脚。请按[返修说明](hardware/README.md#rev1-返修)拆除 R1 并完成飞线。rev2 已修正布线，保留 R1。

## 当前进度

本仓库提供 PCB、BOM 和固件源码，已同步电子书阅读器（`ebook_reader-v2`）、复古模拟器（`emulator` app_ver 3）以及统一 UI/菜单/弹窗后的媒体与工具应用。两版 NAND 镜像已在现有构建环境完成打包校验，仓库未附预编译镜像。实机上首次进入录音或切换到试听时可能听到轻微咔哒声，模拟器音量控制与部分待修项仍在迭代中。

## 项目来源

这是基于 [Rhodes E-Pass Buildroot a3.0-rc2](https://github.com/rhodesepass/buildroot/tree/a3.0-rc2) 和 [v0.6 硬件](https://github.com/rhodesepass/hardware/tree/jlc0.6) 的社区改版。根目录保留 Buildroot 构建树，改动集中在 [hardware/](hardware/) 和 [passport/](passport/)。

[项目署名与许可说明](passport/firmware/NOTICE.md) · [上游 SDK 原始说明](UPSTREAM.md) · [Buildroot 许可](COPYING) · [硬件许可](hardware/LICENSE) · [应用与第三方来源](passport/README.md#来源与许可)
