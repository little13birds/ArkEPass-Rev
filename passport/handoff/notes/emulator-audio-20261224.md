# Emulator 音频输出（2026-12-24）

## 状态

- 来源：`temp2/audio/emulator-audio.patch` / 完整 `applications/emulator` 目录
- 已合入应用分支 `ebook-navigator-v4`
- 合入 commit：`6493803 Add emulator 48kHz audio output`
- 改动 13 文件（+790/−14）：8 个修改文件、5 个新增文件；仅改 `applications/emulator/`
- `app_ver` 2 → 3
- 已重新构建并校验最新 Rev1/Rev2 完整镜像；**Rev1 已烧录并回读校验成功，实板音频尚未测试**；Rev2 未烧录

## 实现

- 固定输出 `48000 Hz / 2ch / S16_LE`，TinyALSA 从 `/proc/asound/cards`
  找 `Passport-TAC5242`。
- 首次成功进入游戏时 `epass_audio_acquire()` → `pcm_open()` → writer 线程；
  之后整个应用进程复用同一 PCM。切换 ROM、暂停/继续、RESTART 只 reset
  ring/重采样并继续写同一设备，不 close/open。
- 暂停菜单和 ROM 列表期间保持焦点/PCM；退出应用才停 writer → join →
  pcm_close → epass_audio_release。失败路径同样释放。
- 声卡被音乐/录音占用、开 PCM 失败：静音继续游戏，不进入错误页；下一次新
  进入游戏再尝试。writer 运行中不可恢复的写错误会置 failed，当前进程后续
  静音。
- QuickNES：`GET_TARGET_SAMPLE_RATE=48000`，`av_info` 实际 48000，旁路不
  重采样。
- Gambatte：实际 32768 Hz → 48000 Hz；gpSP：实际 65536 Hz → 48000 Hz；
  用 Q20 整数线性插值，无浮点/无新依赖。
- 回调只写 16384 stereo-frame 有界 ring（64 KiB，mutex 仅短临界区）；
  一个 writer pthread 按 512-frame 写 ALSA，支持部分写/EINTR。
- ring 满丢新样本并累计 dropped_frames；空/暂停补零；初次 prepare 最多
  3 次，`EPIPE/EBADFD/ESTRPIPE` 时 `pcm_prepare` 最多重试 3 次。

## 合入后重跑测试

- Host CTest（GCC13 x86_64）：**6/6 PASS**
  - `emulator_pad`、`emulator_roms`、`emulator_ui`、`emulator_core`、
    `emulator_app`、`emulator_audio`
- ARM Buildroot GCC8.4 soft-float：`emulator` 与 6 个测试目标全部构建成功
- ARM qemu-arm：**6/6 PASS**
  - 新增 `emulator_audio` 覆盖 48000 旁路、32768→48000（4096→5999）、
    65536→48000（4096→3000）、44100→48000（4096→4458）、插值/reset/
    ring 满与绕回。
- 实测输出摘要：
  - Gambatte `audio_rate=32768`，sink 197777 frames，nonzero 8870
  - QuickNES `audio_rate=48000`，sink 13580 frames，nonzero 1664
  - gpSP `audio_rate=65536`，sink 197249 frames，**nonzero 0**
- `firmware/test-v7-media.sh` 再次 PASS
- 日志在构建机 `build/logs/emulator-audio-host-*.log`、
  `emulator-audio-arm-*.log`、`v7-media-after-audio.log`

## 未完成/风险

- **没有实板听音/CPU/延迟实录**。qemu-arm 没有真实 TAC5242；仍需在 Rev1 实板
  验证 GB/NES/GBA 出声、切 ROM、暂停/继续/RESTART、退出后音乐/录音拿锁、
  变调/咔哒/xrun/CPU。
- gpSP 在测试里收到 197249 帧但全为 0。可能只是测试 ROM 无声；合入后仍只能
  证明回调帧数/重采样，不能证明 GBA 实际出声。需要用真实游戏或实板确认。
- 暂停/ROM 列表期间保持音频焦点与 PCM 是已确认的进程级策略；若要求暂停后
  音乐可拿回焦点，需要另行设计。
- 首版没有音量/静音 UI、存档/读档、录音导出。

## 交付与镜像

最新 Rev1/Rev2 完整镜像（均含 ebook Navigator v4 + emulator 音频）及 SHA-256
见 [当前交接](README.md#最新完整镜像) 或
[Rev1 SHA256SUMS](../releases/custom/a3.0-rc2-rev1-nand-apps-20261224-073125/SHA256SUMS) /
[Rev2 SHA256SUMS](../releases/custom/a3.0-rc2-rev2-nand-apps-20261224-073135/SHA256SUMS)。
