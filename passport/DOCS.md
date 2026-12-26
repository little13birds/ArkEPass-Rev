# 项目文档索引

核心原则：**单一真相源**。应用版本与清单直接从 `apps/applications/*/appconfig.json` 与 `manifest.json` 读取，不再靠人工维护跨多文件的版本联动表。

| 文档 | 职责 |
| --- | --- |
| [PROJECT.md](PROJECT.md) | 总览、架构目录、统一 CLI 命令与自动生成的 9 项内置应用表（含 `quick_start-v2`） |
| [handoff/README.md](handoff/README.md) | 当前构建状态、最新镜像校验与待实板验收项 |
| [firmware/README.md](firmware/README.md) | 驱动、统一 `staging/ -> NAND + QEMU` 打包与 `--erase-data` 烧录规则 |
| [hardware/board-revisions.json](hardware/board-revisions.json) | Rev1/Rev2 硬件引脚定义 |
| [hardware/SHA256SUMS](hardware/SHA256SUMS) | PCB `.epro2`/iBOM 与 `buildroot-a3.0-rc2.tar.gz` 校验 |
| [firmware/rootfs-overlay/NOTICE.md](firmware/rootfs-overlay/NOTICE.md) | 第三方来源与许可 |
| [tools/epass_flasher_V2/readme.md](tools/epass_flasher_V2/readme.md) | Windows 烧录器说明 |
| [tools/wp/README.md](tools/wp/README.md) | 3D 视差壁纸离线压制脚本说明 |
| [handoff/notes/](handoff/notes/) | 历史与专题设计记录（电子书 Navigator v4、模拟器音频、动态壁纸、Windows QEMU 模拟器） |
| [apps/applications/emulator/README.md](apps/applications/emulator/README.md) | 复古模拟器架构、按键、音频、存档与构建说明 |
| [apps/applications/emulator/LICENSES.md](apps/applications/emulator/LICENSES.md) | GPL-2.0 核心许可隔离说明 |
| [fork/README.md](fork/README.md) | 对外公开仓 `ArkEPass-Rev` 说明（仅执行 `scripts/stage_public.py` 发布时更新） |

## 自动校验命令

- `python scripts/passport.py docs`：重新生成 `PROJECT.md` 应用表。
- `python scripts/passport.py lint`：校验教程 `shots/360/` 引用完整性、标题宽度以及 `PROJECT.md` 应用表一致性。
- `python scripts/passport.py verify`：校验仓库状态与 `out/firmware/` 内全部 `SHA256SUMS`。
