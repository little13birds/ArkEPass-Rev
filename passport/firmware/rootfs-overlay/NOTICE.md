# ArkEPass-Rev — 项目来源与许可

改版作者及维护者：littlebird（GitHub: little13birds）

Fork: https://github.com/little13birds/ArkEPass-Rev

Original: Rhodes E-Pass（罗德岛电子通行证），白银（inapp@iccmc.cc）、伊卡洛斯sama、薄云及其他贡献者。

- 原项目：https://github.com/rhodesepass
- 固件基线：https://github.com/rhodesepass/buildroot/tree/a3.0-rc2
- 硬件基线：https://github.com/rhodesepass/hardware/tree/jlc0.6
- 桌面程序：https://github.com/rhodesepass/drm_app_neo
- 附加应用：https://github.com/rhodesepass/epass-applications

## 许可

- PCB 改版继承上游的 CERN Open Hardware Licence Version 2 — Permissive（CERN-OHL-P-2.0），完整文本位于公开仓库 hardware/LICENSE。
- Buildroot 及其组件按各自随附的许可和源码声明，Buildroot 的许可见仓库根目录 COPYING。
- 桌面程序及其改版遵循 GPLv3，完整桌面许可随固件安装为 COPYING.launcher。
- 音乐界面源自 SonixOS，相关 GPLv3 文本随音乐播放器安装为 LICENSE.Sonix。Source Han Sans 字体使用 SIL Open Font License 1.1，见 LICENSE.font。其余解码库、字体及读音词典沿用各自许可，详见仓库内各自的许可文件及 passport/README.md。
- 电子书阅读器使用 crengine-ng 0.9.15（commit 054956e710a0bfe7e348b0e9e29eb9bdcea2db13，GPL-2.0-or-later；上游 https://gitlab.com/coolreader-ng/crengine-ng ）。完整 GPLv2 文本随固件安装为 COPYING.crengine-ng；对应源码位于 ArkEPass-Rev 仓库的 applications/ebook_reader/vendor/crengine-ng 目录。
- 复古模拟器使用 Gambatte libretro（GPL-2.0-only）、QuickNES Core（LGPL-2.1-or-later）与实验性 GBA 核心 gpSP（GPL-2.0-or-later）；对应固定源码快照位于 ArkEPass-Rev 仓库的 applications/emulator/third_party 目录，许可全文与第三方声明随应用安装为 /app/emulator/LICENSES.md、/app/emulator/NOTICES.md 与 /app/emulator/licenses/。
- 原项目和第三方的版权及许可声明随相应组件保留。

电子通行证原设计及改版与鹰角网络没有直接或间接的关联。相关游戏素材版权属于其原权利人。

原项目及改版均按“原样”提供，不附带任何形式的明示或默示担保，具体权利与责任以相应许可证文本为准。
