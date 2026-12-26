# ArkEPass v0.6 当前交接（`passport_prj`）

最后更新：2026-12-26。

## 当前基线

- 工作区：`passport_prj`（根控仓 `manifest.json` + 统一入口 `scripts/passport.py`）
- 应用仓 `apps/`：分支 `arkepass-rev`（含 `common/epass_font/epass_font.h` 双路径字体解析器、移除重复 `sonix_music/font.otf` `3.49 MB`、2026-12-26 全部 8 应用修复、`video_player-v13` 透明旋转覆盖层 + 不暂停双栏、`2 px` 进度条、`quick_start-v2` 11 专题重写及 77 张单源 `360/` 截图）
- 启动器仓 `launcher/`：分支 `arkepass-rev`（基于 `da86dac`，已取代旧版 `17` 个 `prts-*.patch`，`font_registry.c` 复用 `epass_font.h` 双路径解析）
- 最新已验证本地镜像：`a3.0-rc2-rev1-nand-v0.6-20261226-165335`（`rootfs_ubi.img` **`21,757,952 B` / `166/224 PEBs`**，较上版净省 **`3.62 MiB`**；QEMU 实测默认 `/usr/share/fonts/epass/` 与 `/sd/resources/fonts/fonts.ini` 动态切换均通过）
- 上一版已实机烧录：`a3.0-rc2-rev1-nand-apps-20261226-152455`（`rev1`，`--window --erase-data`，`15:30:24 SUCCESS`）

## 当前实板验收项

1. `video_player-v13` 播放中切 `90° / 270°`：核对 UI/字幕旋转方向是否与 `cedrus-rotate` 硬旋一致（若相反，翻转 `apps/applications/video_player/src/port/platform.c` 中的 `90/270` 分支）。
2. `video_player-v13` 短按 `3` / 进度编辑 / 长按 `3` 快捷菜单 / 长按 `4` 音量覆盖：确认不暂停视频且无残留按键徽章。
3. `video_player-v13` 与 `ebook_reader-v2` 沉浸态底部 `2 px` 进度条。
4. `emulator-v3` 音画、`.sav`/`.state` 存档、UTF-8 文件名、体感方向模式。

## 历史与专题记录

- [电子书 Navigator v4](notes/ebook-navigator-v4-20261224.md)
- [模拟器音频输出](notes/emulator-audio-20261224.md)
- [动态壁纸实验](notes/dynamic-wallpaper-20261223.md)
- [壁纸存储格式](notes/wallpaper-storage.md)
- [Windows QEMU 模拟器设计](notes/windows-qemu-sim-design.md)
