# 固件构建与烧录说明（`passport_prj`）

基线为官方 Buildroot `a3.0-rc2`（Linux `5.4.99`，`device_rev=0.6`），默认面向 `360p` 机种（`/root/app_360`），同时附带 `720p` 档（`/root/app_720`）。`--rev rev1|rev2` 选择板型设备树与硬件配置（详见 [board-revisions.json](../hardware/board-revisions.json)）。

> **Rev1 硬件提示**：拆除 R1，电池分压改接 `PA2 / ADC2`，`PA1` 输出 Codec `FSYNC / DA_LRCK`；**Rev2 正常装配无需飞线**。

## 目录说明

- `drivers/`：`passport-clock.c`、`passport-screen.c`、`passport-tac5242.c`、`profile.dts`、`st-lsm6ds3trc-motion.patch`、`suniv-i2s-wss.patch`
- `fonts/`：统一系统默认正文字体 `SourceHanSansSC-Regular.otf`（`8,364` 码点，含 `★☆♪♫` 等符号）与双路径说明 [fonts/README.md](fonts/README.md)
- `rootfs-overlay/`：`NOTICE.md`、`S17passport-screen`、`S18passport-hw`、`sdmount`
- `scripts/`：`build-sd.sh`、`patch-audio-session-supervisor.py`、`patch-preinit-music-v6.py`、`test-screen.c`、`test-v7-media.sh`、`test-wallpaper.py`、`verify-sd.py`
- `ubinize-rootfs.cfg`：NAND 24 MiB UBIFS 卷配置（独立存放，不依赖完整 Buildroot 源码树）

## 统一构建（NAND + QEMU 同源 `staging/`）

```bash
python scripts/passport.py build --rev rev1 --pull
```

该命令执行：
1. 本地门禁：`lint`（`quick_start` 77 张截图引用/分辨率/标题宽度 + `PROJECT.md` 应用表校验）；
2. Git Bundle 同步：只从 `apps/` 和 `launcher/` 的 `HEAD` 提交同步至远端构建机（脏工作树默认拒绝，开发调试可加 `--allow-dirty`）；
3. 远端 `scripts/pack_images.py`：使用固定 SDK 与 `launcher/` 源码树编译全部 9 个应用、`app_360`/`app_720`、`st_lsm6dsx.ko` 到单一 `out/staging/`；由 `360/` 派生 `180/` 缩略图；生成含真实 Git SHA 与逐文件 SHA-256 的 `release-manifest.json`（同时写入设备 `/etc/arkepass-manifest.json`）；
4. 同一份 `rootfs` 树打包 `boot.itb` + `rootfs_ubi.img`（默认省略 `shots/360/`，可用 `--include-720-shots` 启用），并叠加 `qemu-base/` 生成全新的 `out/qemu/qemu-rootfs.ext4`；
5. 拉回本地并校验 `SHA256SUMS`。

## NAND 烧录规范

统一显式传入 `--erase-data`（清空板载数据分区含旧 OverlayFS 副本，不影响 SD 卡）。推荐通过统一入口执行，自动校验 `release-manifest.json` 的 `board_rev` 并把日志写入 `out/logs/flash/`：

```bash
python scripts/passport.py flash --rev rev1
```

需要回读校验时追加 `--readback`。
