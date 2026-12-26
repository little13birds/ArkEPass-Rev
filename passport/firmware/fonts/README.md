# 字体双路径规范（ArkEPass-Rev）

本项目统一收口全部应用与桌面启动器的字体查找逻辑至 **`apps/applications/common/epass_font/epass_font.h`**，严格保留**两种干净路径**，不再在任何应用目录私藏重复字体（已移除原 `sonix_music/font.otf`，`3.49 MB`）。

## 1. 系统默认路径（NAND 保底，无卡可用）

位于 `/usr/share/fonts/epass/`（由 Buildroot `epass-fonts.pc` 与 `firmware/fonts/` 维护）：

| 角色 | 默认文件名 | 说明 |
| --- | --- | --- |
| `body` | `SourceHanSansSC-Regular.otf` | `1.99 MB`，**`8,364` 码点**（含全部原系统假名/汉字/标点 + `★☆♪♫•·✓×÷±≈≠≤≥←→↑↓↔`） |
| `title` | `SourceHanSerifSC-Heavy.otf` | `2.94 MB`，启动器衬线标题 |
| `display` | `BebasNeue.otf` | `62 KB`，数字/编号展示 |
| `icon` | `Font-Awesome-7-Free-Solid-900.otf` | `18 KB`，图标字形 |

## 2. SD 卡公用资源路径（用户可替换 / 可放全字库，不占 NAND）

位于 **`/sd/resources/fonts/`**，支持放置完整 `15–23 MB` 的 `.otf` / `.ttf` / `.ttc` 全字库或自定义字体：

```text
/sd/resources/fonts/
├── fonts.ini                       # 可选：映射任意文件名（仅允许单层安全文件名，拒绝 ../ 与绝对路径）
├── body.otf / body.ttf             # 可选：覆盖全系统正文 UI 与应用内字体
├── title.otf / title.ttf           # 可选：覆盖启动器标题字体
├── display.otf / display.ttf       # 可选：覆盖数字/英文展示字体
├── icon.otf / icon.ttf             # 可选：覆盖图标字体
└── fallback.otf / fallback.ttf / fallback.ttc  # 可选：供电子书 crengine 追加生僻字/韩日/符号兜底
```

`fonts.ini` 示例：

```ini
# 注释以 # 或 ; 开头；修改后重启应用或启动器生效
body = LXGW WenKai.ttf
fallback = NotoSansCJK-Regular.ttc
```

## 3. 统一解析优先级（`epass_font_resolve`）

1. 应用显式诊断环境变量（如 `SONIX_FONT_PATH` / `EBOOK_FONT_PATH` / `EMU_UTF8_FONT_PATH`）
2. 全局诊断环境变量 `EPASS_FONT_PATH`（仅 `body`）
3. 目录覆盖环境变量 `EPASS_FONTS_DIR`（WASM / 主机测试）
4. SD 公用资源目录 `<EPASS_RESOURCES_ROOT 或 /sd/resources>/fonts/`（`fonts.ini` → `<role>.{otf,ttf}` → 标准文件名 `.otf/.ttf`）
5. 编译期 `FONT_*_PATH` 宏（`epass-fonts.pc`）
6. `FONT_REGISTRY_DIR/<标准文件名>`
7. `/usr/share/fonts/epass/<标准文件名>`（`fallback` 额外支持 `/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc`）
