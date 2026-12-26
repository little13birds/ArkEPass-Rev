# 电子书 Navigator v4、图片查看与异步版式（2026-12-24）

## 状态

- 应用仓库：`upstream/epass-applications`
- 分支：`ebook-navigator-v4`，基于 `emulator-perf @ 089bbcd`
- HEAD：`6493803 Add emulator 48kHz audio output`（ebook 部分完成于 `e2a960c`）
- 尚未把该分支合入 `emulator-perf`；工作树干净
- 本轮完成 QEMU/主机回归和完整镜像构建；**Rev1 已烧录并回读校验成功，实板功能待测；Rev2 未烧录**

提交链（从 `089bbcd` 之后）：

```text
9db5249 Autosave ebook progress on a background writer
b5a1b52 Implement ebook Navigator v4 console and progress edit
cc9e5cf Test Navigator long-press quick menu and release swallow
d40cdc9 Test all six Navigator actions and return flows
fd8ddf6 Add original-image list and fullscreen viewer
e2a960c Move ebook style relayout off the UI thread
6493803 Add emulator 48kHz audio output
```

## 已实现行为

### 阅读页与 Navigator v4

- 干净阅读页短按 `3` 打开底部 Navigator；长按 `3` 400 ms 打开共享快捷菜单
  （只有“添加书签”）；长按后的释放被吞掉。
- Navigator 为底部全宽 140 px 控制台，覆盖正文底部；固定六按钮：
  `进度 / 目录 / 书签 / 图片 / 设置 / 详情`，初始焦点 `进度`。
- Navigator 内 `1/2` 每次只移动一项，无连发、无长按；`3` 按下即执行；
  `4` 关闭回干净阅读。
- 六个按钮各自进入现有目录/书签/设置/详情或新图片/进度流程，返回后不重新
  弹 Navigator。

### 进度调节

- 进入后显示白色 `epass_timeline` 游标与独立纯数字游标页码，450 ms 明暗
  相位；实际页码/实际百分比/蓝色进度条仍显示已渲染的实际页。
- 按住 `1/2` 时，每次 tick 的按档步进都立即重绘**界面游标、游标页码和
  时间线 UI**；按住期间不调用 `reader_request_page`。
- 松开方向键后，仅当 preview 不同于实际页时调用一次
  `reader_request_page(preview)`；page_pending 时忽略 3/4。
- 页面渲染完成后仍在进度编辑态，实际蓝条/当前页切到新页；`3` 或 `4`
  完成编辑返回 Navigator，再按 `4` 才关闭。不会保存预览页。

### 页面图片查看

- Navigator 的固定 `图片` 槽始终存在。当前页有至少 1 张图时，打开共享
  popup 列表（只有 1 张也列），按阅读顺序显示 `图片 1...`；最多显示 8 项。
- 选择后用 EPUB 原始图片解码，等比 contain 到 360×640 RGB565，黑底居中
  全屏显示；按 `4` 关闭回干净阅读。禁止从页面 RGB565 缓冲裁剪放大。
- 无图或解码/内存失败显示提示，不重排按钮，不显示模糊图。
- 没有页面内点击热点/候选矩形；用户确认只需要列表选择单张图片放大。

### 自动保存与异步版式

- 新增独立进度 writer 线程：页面渲染成功后 1.5 s debounce 自动保存；新快照
  覆盖旧待写快照。离页、书签、TOC、书签列表、设置、销毁均同步等待 flush。
  保存只取实际页；运行期不阻塞 UI fsync；失败不打断阅读。
- `render_job_kind=2` 新增异步 style job：worker 执行
  `ebook_engine_set_style` 并恢复 location；UI 立即显示“正在应用版式”占位。
  成功后 UI 再排普通页渲染；失败 worker 回滚旧 style，UI 重渲染旧页并提示。
  `page_pending` 时再次修改字号/主题会给“正在应用版式，请稍候”提示。

## 测试证据

- `tests/static_audit.py`：`PASS checks: 81`
- host `engine_smoke`：11 本书，`SUMMARY books=11 failures=0`
- host `engine_edges`：`EDGE SUMMARY failures=0`
- ARM/LVGL QEMU `ebook_flow`：`EBOOK FLOW PASS`
  - 覆盖自动保存、Navigator 短/长 3、无连发、六个按钮、目录/书签/设置/详情返回、
    图片列表（3 图同页）与全屏原图、失败回滚、异步版式
  - 新版式提交 `commit_setting` 返回耗时 18 ms
  - 截图：`ui-06-navigator`、`ui-07-progress-edit`、`ui-08-progress-applied`、
    `ui-09-image-hint`、`ui-10-image-viewer`、`ui-11-style-loading`、`ui-12-style-done`
- `firmware/test-v7-media.sh`：`PASS: v7 media smoke tests`
- QEMU/构建日志在构建机 `~/passport_prj/build/logs/`：
  `ebook-style-build.log`、`engine-host-smoke.log`、`engine-host-edges.log`、
  `v7-media-ebook-final.log`

## 本轮完整镜像

均从最新源码重新构建并由构建脚本校验；未知/不受支持的镜像不使用。

| 板型 | 本地镜像目录 | boot.itb SHA-256 | rootfs_ubi.img SHA-256 | 烧录 |
| --- | --- | --- | --- | --- |
| Rev1 | [a3.0-rc2-rev1-nand-apps-20261224-073125](../releases/custom/a3.0-rc2-rev1-nand-apps-20261224-073125/SHA256SUMS) | `0a70fcd99cc577f095d7ffd9dcff50995be6de43b204710d382c04e7405ffe63` | `3e2633513746febbdba4527d19615219cd754ca286324ac429162bf8a287e507` | 已烧录，boot/rootfs 回读一致 |
| Rev2 | [a3.0-rc2-rev2-nand-apps-20261224-073135](../releases/custom/a3.0-rc2-rev2-nand-apps-20261224-073135/SHA256SUMS) | `3ccec035c42027ddec5ba6b2084da983e39a49261a361979ced0c2f74fbe6203` | `2c969aee9b19868fe60240bb719dcd60e6268bdb161b431bbf0fee8b8b9ff808` | 未烧录 |

## 已知边界

- 共享 popup 上限 8 项：一页超过 8 张图时只列前 8 张。
- 图片查看器首版只做完整原图 contain，不含放大手势、平移、旋转或局部细节缩放。
- 图片枚举顺序来自 crengine 页面范围遍历（阅读顺序）；没有页面点击热点。
- 实板功能尚未验证本轮新增 UI/版式/图片流程；QEMU 与主机测试不等同于实板性能。
