# ArkEPass-Rev 固件与应用

[项目首页](../README.md) · [硬件选版](../hardware/README.md) · [上游 SDK 原文](../UPSTREAM.md)

## 源码位置

| 路径 | 用途 |
|---|---|
| [firmware](firmware/) | 设备树、I²S 与 IMU 驱动、桌面补丁和制包脚本 |
| [overlay/epass-applications](overlay/epass-applications/) | 覆盖到指定版本的应用仓库，含自制应用、公共按键与存储组件 |
| [board-revisions.json](../hardware/board-revisions.json) | 板型对应的电池采样通道、I²S 和 SPI 接线 |
| [tools](tools/) | Windows 烧录辅助脚本，使用前需核对镜像路径和板型 |

## 在 Linux 构建

在普通用户可写的目录下检出定制分支。

```bash
git clone --branch passport-rc2 --single-branch https://github.com/little13birds/ArkEPass-Rev.git
cd ArkEPass-Rev
```

使用区分大小写的原生文件系统和普通用户。先按 [Buildroot 主机要求](https://buildroot.org/downloads/manual/manual.html#requirement) 安装依赖，另备 Git、Python 3、CMake 3.28、patch、fakeroot 和 rsync。以下命令在全新检出的仓库根目录执行，任一步失败即停止。首次下载上游依赖需要联网。

```bash
set -eu
export JOBS=8
out="$PWD/passport/build/a3.0-rc2-lf"
mkdir -p passport/build/logs passport/upstream
make O="$out" rhodesisland_epass_defconfig
make O="$out" -j"$JOBS"
echo 0 > passport/build/logs/a3.0-rc2.exit

cd passport
git clone https://github.com/rhodesepass/epass-applications.git upstream/epass-applications
git -C upstream/epass-applications checkout --detach b81e529bcfdeab05807a6a41175253306688cef0
cp -a overlay/epass-applications/. upstream/epass-applications/
rev=rev2
bash firmware/build-sd.sh --rev "$rev"
bash firmware/build-nand.sh --rev "$rev" --with-apps
```

输出在 `passport/build/firmware/`。首板返修后将 rev 改为 rev1，依次重跑最后两条命令。NAND 制包复用同版本的 SD 构建结果。请先备份设备，确认屏幕、板型和存储器匹配。这里提供开发源码，尚未从这个公开目录全新编译及双板实测。Windows 辅助脚本另需官方烧录工具及驱动，执行前先阅读参数和路径。

## 播放与录音

启动器将板载音乐、视频、录音、姿态工具、壁纸管理、电子书阅读器与复古模拟器排在前面。SD 卡应用保留原有顺序。

- 视频首页提供视频列表、最近播放、上次播放和设置。1 / 2 移动，3 确认，4 逐层返回。列表长按 3 查看详情。播放时短按 1 / 2 调音量，长按快退或快进，长按 3 调音量。短按 3 打开播放控制，再按 3 暂停或继续。
- 将同名 UTF-8 字幕放在视频旁，例如 `/sd/video/demo.mp4` 和 `/sd/video/demo.srt`。支持 .srt 和 .SRT，最多 256 KiB、4096 条、每条两行，每行最多 256 字节。控制面板显示期间暂时隐藏字幕。可在视频设置中关闭。
- 录音机首页预开采集设备，进入预览或录音后才读取样本。相同采样率复用设备，录放切换会释放另一方向。音乐按实际采样率打开设备，视频与音乐在应用内保留可复用的输出句柄。仍需实板确认切换音源和采样率时的声音。

[视频首页预览](video-home-v10.png)

## 版本与验证

当前公开代码包含音乐 v23、视频 v13、录音 v19、姿态工具 v11、壁纸管理 v7、电子书阅读器 v2（基于 crengine-ng）以及复古模拟器（`app_ver` 3，含 `gambatte`、`quicknes`、`gpsp` 三个 libretro 核心及 48 kHz 音频输出）。应用包版本与 PCB 版本独立。`ebook_reader` 与 `emulator` 含 C++ 源码，构建环境需启用 Buildroot C++ 工具链与 `libstdc++.so.6`。此前的源码基线见 [797d09e](https://github.com/little13birds/ArkEPass-Rev/commit/797d09e)。两版 NAND 镜像已在现有构建环境完成打包校验；全新检出后的完整构建及部分新功能实板回归（如模拟器音量调节与 gpSP 显示）仍待验证。

## 来源与许可

改版作者及维护者 littlebird（[ArkEPass-Rev Fork](https://github.com/little13birds/ArkEPass-Rev)）。Original 为 [Rhodes E-Pass](https://github.com/rhodesepass)，原作者白银、伊卡洛斯sama、薄云及其他贡献者。完整署名见 [项目来源与许可](firmware/NOTICE.md)。

Buildroot 基线 `2253465f885e7a51669b477db40261ddfeae2b1c`。应用覆盖层基于 [epass-applications](https://github.com/rhodesepass/epass-applications)，桌面补丁针对 [drm_app_neo](https://github.com/rhodesepass/drm_app_neo/tree/da86dacbb492e3df4c5e10d601cf140d8cf622a9)。音乐界面移植自 SonixOS，见 [许可证](overlay/epass-applications/applications/sonix_music/LICENSE.Sonix)。电子书排版引擎使用 crengine-ng，模拟器各 libretro 核心的许可与源码合规说明见 [emulator/LICENSES.md](overlay/epass-applications/applications/emulator/LICENSES.md)。检索读音数据来自 Unicode Unihan 和 [EDRDG KANJIDIC2](https://www.edrdg.org/wiki/index.php/KANJIDIC_Project)，读音表经提取、转写与合并，相关派生数据沿用 [CC BY-SA 4.0](https://creativecommons.org/licenses/by-sa/4.0/)。第三方源码、数据及字体保留各自许可证与署名。
