# Rhodes E-Pass · Rev1 / Rev2

面向 F1C200S、v0.6 0603 主板和 360×640 HSD 配置的社区改版。基于 [官方 Buildroot a3.0-rc2](https://github.com/rhodesepass/buildroot/tree/a3.0-rc2)，保留上游目录结构。定制内容集中在两个目录。

- [hardware](hardware/README.md) 提供两版 PCB、设计 BOM、首板交互 BOM 和返修说明。**rev1 固件要求完成飞线，rev2 正常装配。**
- [passport](passport) 提供板级驱动、设备树、启动器补丁、媒体应用和构建脚本。音乐、录音、视频、姿态立方体和动态壁纸共用一套应用源码。仅板级配置随 rev 改变。

## 本轮操作与验证

启动器将板载音乐、视频、录音、姿态立方体、动态壁纸排在前面。SD 卡应用保留原有顺序。

- 视频首页提供视频列表、最近播放、上次播放和设置。1 / 2 移动，3 确认，4 逐层返回。列表长按 3 查看详情。播放时短按 1 / 2 调音量，长按快退或快进，长按 3 调音量。短按 3 打开播放控制，再按 3 暂停或继续。
- 将同名 UTF-8 字幕放在视频旁，例如 `/sd/video/demo.mp4` 和 `/sd/video/demo.srt`。支持 .srt 和 .SRT，最多 256 KiB、4096 条、每条两行，每行最多 256 字节。控制面板显示期间暂时隐藏字幕。可在视频设置中关闭。
- 录音机首页预开采集设备，进入预览或录音后才读取样本。相同采样率复用设备，录放切换会释放另一方向。音乐按实际采样率打开设备，视频与音乐在应用内保留可复用的输出句柄。仍需实板确认切换音源和采样率时的声音。

开发版使用音乐 v11、视频 v10、录音 v8。之前的源码基线可查看 [797d09e](https://github.com/little13birds/ArkEPass-Rev/commit/797d09e)。应用包版本与 PCB 版本独立。本轮在既有 Linux 构建树上通过 ARM 编译、QEMU 媒体回归及两版 NAND 打包校验。尚未上板验证。仓库不含成品镜像。

[视频首页预览](passport/video-home-v10.png)

## 在 Linux 构建

使用区分大小写的原生文件系统和普通用户。先按上游要求安装 Buildroot 依赖，另备 Git、Python 3、CMake 3.28、patch、fakeroot 和 rsync。以下命令在全新检出的仓库根目录执行，任一步失败即停止。首次下载上游依赖需要联网。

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

## 来源

Buildroot 基线 `2253465f885e7a51669b477db40261ddfeae2b1c`。应用覆盖层基于 [epass-applications](https://github.com/rhodesepass/epass-applications)，桌面补丁针对 [drm_app_neo](https://github.com/rhodesepass/drm_app_neo/tree/da86dacbb492e3df4c5e10d601cf140d8cf622a9)。音乐界面移植自 SonixOS，见 [许可证](passport/overlay/epass-applications/applications/sonix_music/LICENSE.Sonix)。检索读音数据来自 Unicode Unihan 和 [EDRDG KANJIDIC2](https://www.edrdg.org/wiki/index.php/KANJIDIC_Project)，读音表经提取、转写与合并，相关派生数据沿用 [CC BY-SA 4.0](https://creativecommons.org/licenses/by-sa/4.0/)。第三方源码、数据及字体保留各自许可证与署名。

---

# 明日方舟 电子通行证 Buildroot SDK

基于aodzip老师的buildroot-tiny200 发行版，更改rootfs文件系统为UBIFS，在Uboot层做了dtoverlay，并进行硬件解码相关的修补。

本buildroot是“四合一”buildroot，可以生成Kernel、U-boot、rootfs、epass_drm_app。

默认用户名：root 默认密码：toor

电子通行证文件相关位于：buildroot-epass/board/rhodesisland/epass目录下

## 如何构建系统
以下指令仅在ubuntu 24.04测试可用，如果您使用了其他发行版可能有所不同，请自行解决。

### 安装工具包
``` shell
sudo apt install wget unzip build-essential git bc swig libncurses-dev libpython3-dev libssl-dev mtd-utils
sudo apt install python3-distutils fakeroot
```

### 克隆本仓库
```shell
git clone https://github.com/inapp123/buildroot-epass
```

### 应用 defconfig

**请注意：应用defconfig会覆盖你之前的所有的配置！！**

**一般来说只需要应用一次**

```shell
cd buildroot-epass
make rhodesisland_epass_defconfig
```

### 构建

Buildroot在构建时会下载所有源码。对于国内等网络环境特殊的情况，可使用相关手段连接网络，或下载编译源码包：

```
通过网盘分享的文件：epass-dl.tar.gz
链接: https://pan.baidu.com/s/1eCxZEsx1CHZdeZn9TVkyzg?pwd=34qg 提取码: 34qg 
--来自百度网盘超级会员v4的分享
```

放到buildroot目录下然后解压：

```shell
tar xzvf epass-dl.tar.gz
```

开始构建

```shell
make
```
构建的结果在output/images中。其中：

* U-boot: u-boot-sunxi-with-nand-spl.bin
* Boot分区（包括kernel和设备树）: boot_ubi.img
* Rootfs（包括epass_drm_app等）: rootfs_ubi.img

### 重新构建内核及设备树
```shell
./rebuild-kernel.sh
```

### 重新构建U-boot
```shell
./rebuild-uboot.sh
```

### 直接烧录系统

需要先安装[XFEL](https://github.com/xboot/xfel)和dfu-util

首先准备bootenv.txt，内容为：

```
device_rev=0.3
screen=hsd
(这里加一个换行，然后加一个\\0x00)
```

> 注意：这里的device_rev和screen需要根据你的设备实际情况填写。
> device_rev: 0.2/0.3/0.5/0.6
> screen: boe/hsd/laowu

然后执行：
```shell
xfel spinand erase 0 0x8000000
xfel spinand write 0 u-boot-sunxi-with-nand-spl.bin
xfel spinand write 0xfa000 bootenv.txt
xfel reset

dfu-util -R -a boot -D boot_ubi.img
dfu-util -R -a rootfs -D rootfs_ubi.img
```

## 更新说明

当更新了epass_drm_app后，需要bump这里的buildroot package：

在package/epass_drm_app/epass_drm_app.mk中，将EPASS_DRM_APP_VERSION改为新的版本号。

## 使用docker 启动构建环境

> dockerfile会把APT源替换为国内源，以提高下载速度。
> 如果你需要使用国外源，请手动注释Dockerfile中的APT源替换的命令。

```shell
docker build \
  --build-arg UID=$(id -u) \
  --build-arg GID=$(id -g) \
  --build-arg USERNAME=$(whoami) \
  -t epass-buildroot .
```

然后进入容器：
```
docker run -it --rm \
    --user $(id -u):$(id -g) \
    -v $(pwd):/buildroot \
    epass-buildroot
```

然后就可以在容器中进行构建了。
``` shell
make rhodesisland_epass_defconfig
make -j$(nproc)
```

# Buildroot Package for Allwinner SIPs
Opensource development package for Allwinner F1C100s & F1C200s

## Driver support
Check this file to view current driver support progress for F1C100s/F1C200s: [PROGRESS-SUNIV.md](PROGRESS-SUNIV.md)

Check this file to view current driver support progress for V3/V3s/S3/S3L: [PROGRESS-V3.md](PROGRESS-V3.md)

## Install

### Install necessary packages
``` shell
sudo apt install wget unzip build-essential git bc swig libncurses-dev libpython3-dev libssl-dev
sudo apt install python3-distutils
```

### Download BSP
**Notice: Root permission is not necessery for download or extract.**
```shell
git clone https://github.com/aodzip/buildroot-tiny200
```

## Make the first build
**Notice: Root permission is not necessery for build firmware.**

### Apply defconfig
**Caution: Apply defconfig will reset all buildroot configurations to default values.**

**Generally, you only need to apply it once.**
```shell
cd buildroot-tiny200
make widora_mangopi_r3_defconfig
```

### Regular build
```shell
make
```

## Speed up build progress

### Download speed
Buildroot will download sourcecode when compiling the firmware. You can grab a **TRUSTWORTHY** archive of 'dl' folder for speed up.

### Compile speed
If you have a multicore CPU, you can try
```
make -j ${YOUR_CPU_COUNT}
```
or buy a powerful PC for yourself.

## Flashing firmware to target
You can flash a board by Linux (Recommended) or Windows system.
### [Here is the manual.](flashutils/README.md)

## Helper Scripts
- rebuild-uboot.sh: Recompile U-Boot when you direct edit U-Boot sourcecode.
- rebuild-kernel.sh: Recompile Kernel when you direct edit Kernel sourcecode.
- emulate-chroot.sh: Emulate target rootfs by chroot.
