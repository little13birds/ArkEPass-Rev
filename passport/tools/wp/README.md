# Passport 3D 壁纸制作与播放管线

本目录用于存放与生成 Passport `rev1`（`360×640` 屏、F1C200S + Cedrus V4L2 硬解 + `cedrus-rotate` + LSM6DS3TR-C IMU）专用的 **3D 静态壁纸** 资源与离线推理工具链。

---

## 1. 算力与工具分工

| 节点 | 硬件 / 环境 | 职责 |
| :--- | :--- | :--- |
| **`build-host`（GPU 推理机）** | `NVIDIA GeForce RTX 3080 (20 GB)`，Conda `sharp` / `da3` + `cuda2048-build` | 3DGS / 深度与内参推理（`.ply` / `.npy`）与 `41×41` 视角网格渲染 |
| **本地 Windows 工作站** | `D:\libs\ffmpeg\bin\ffmpeg.exe`（`libx264` / `ffprobe` / `ffplay`）、[view_3d_wp.py](view_3d_wp.py) | 压制 All-I H.264 `.mp4`、校验关键帧包大小、本地鼠标拖曳视差预览 |
| **Passport `rev1`（板端）** | `wallpaper_3d-v2`（内置于 NAND） | 6 轴 IMU + SLERP `auto_recenter` 查表抽帧，Cedrus 同步硬解并叠加 Key 3 FPS HUD |

> **提示**：在 `build-host` 非交互 SSH 调用 `gsplat` 时需带上 `cuda2048-build`（`CPATH=$CUDA_HOME/targets/x86_64-linux/include`、`LIBRARY_PATH=$CUDA_HOME/targets/x86_64-linux/lib`）并锁定 `TORCH_CUDA_ARCH_LIST="8.6"`，避免找不到 `cuda_runtime.h` 或触发 10 架构全量重编。

---

## 2. 目录与脚本清单

- [static/](static/)：原始静态壁纸原图（`try_thin.jpg`、`try_wide.jpg`，均 `1715×1382`）
- [models/](models/)：`ml-sharp` 权重 `sharp_2572gikvuh.pt` 是当前保留的主流程权重；本地 `DA3NESTED-GIANT-LARGE-1.1/` 是待清理的实验副本，服务器 `build-host:~/passport_prj/wp/models/DA3NESTED-GIANT-LARGE-1.1/` 留有同 SHA-256 备份
- [out/](out/)：基线 `ml-sharp` 输出（`try_thin_9x16`、`try_wide_16x9`，已验证上板）
- [out_da3/](out_da3/)：`DA3NESTED-GIANT-LARGE-1.1` 单图 `gs_head` 测试输出（几何强但原生高斯渲染发糊）
- [out_da3_sharp/](out_da3_sharp/)：`DA3` 焦距 / 深度先验喂给 `ml-sharp` 的对比实验输出
- [sd_card/](sd_card/)：整理好的板端投放镜像目录（壁纸位于 `sd_card/wallpaper/<场景名>/`）
- 核心脚本：
  - [render_wallpaper_grid.py](render_wallpaper_grid.py)：`SHARP` `.ply` -> `41×41` 视角网格帧 + `contact_sheet_3x3.png` + `meta.json`
  - [render_da3_grid.py](render_da3_grid.py)：`DA3` 原生单图 3DGS + `41×41` 渲染对比脚本
  - [export_da3_priors.py](export_da3_priors.py) + [predict_sharp_with_da3.py](predict_sharp_with_da3.py)：导出 `DA3` 焦距与度量深度，分别以 `da3_focal`（仅焦距）和 `da3_aligned`（焦距 + 内置 `depth_alignment`）驱动 `ml-sharp`
  - [view_3d_wp.py](view_3d_wp.py)：本地桌面实时拖动预览任意输出目录（如 `python view_3d_wp.py out_da3_sharp`）

---

## 3. 当前实装网格与编码规格

- **视角网格**：`41×41 = 1681` 帧（`max_tilt_deg = 20.0`、`zoom = 1.06`、`max_disparity = 0.042`），相比早期 `9×9` 显著平滑了回正与跨格过渡。
- **板端分辨率**：
  - 竖屏（`portrait`）：**`432×768`**（适配硬件 16px 对齐，缩放到 `360×640` 屏）
  - 横屏（`landscape`）：**`768×432`**（板端 `cedrus-rotate` 自动旋转 90° 并旋正 IMU 轴）
- **FFmpeg All-I 压制参数**（每帧独立 IDR，Cedrus 零等待任意下标随机解码）：
  ```powershell
  D:\libs\ffmpeg\bin\ffmpeg.exe -y -framerate 30 -i "%04d.png" `
    -c:v libx264 -profile:v high -pix_fmt yuv420p `
    -g 1 -keyint_min 1 -bf 0 -refs 1 -sc_threshold 0 -crf 18 -an `
    out_grid.mp4
  ```

---

## 4. SD 卡投放路径与操作（`wallpaper_3d-v2`）

将场景目录复制到数据 SD 卡根目录的 **`wallpaper/`**（板端路径 `/sd/wallpaper/<场景名>/`），内含：
- `<场景名>_grid.mp4`
- `meta.json`

板端按键：`1` / `2` 切换壁纸，`3` 显示/隐藏信息窗（含**实时 FPS 与解码耗时**），`4` 退出。

## 5. DA3 + SHARP 实验结论（2026-12-05）

此前把 `try_wide_da3_aligned` 与 `try_thin_da3_aligned` 放入 [sd_card/wallpaper/](sd_card/wallpaper/) 做对照。用户反馈标定效果不佳，当前恢复以原版 `ml-sharp` 的 `try_wide_16x9`、`try_thin_9x16` 为主流程。复制到实体 SD 卡时**只复制这两个原版场景目录**；`da3_aligned` 两个目录目前仍留在工作区投放目录，勿随整个目录批量复制。

DA3 实验输出仍保存在 [out_da3_sharp/](out_da3_sharp/) 和 [out_da3/](out_da3/)，生成脚本也保留，供以后分析问题；它们不属于当前推荐投放内容。DA3 远端权重与本地权重 SHA-256 均为 `8ebe871a022ed58d2fc8fdfb2ebdb31d57b60fe39611c849095851a7b7c6020c`。本地重复权重约 6.76 GB，删除请求被自动审批策略以 `blocked by policy` 拦截，**尚未删除**。

手动清理时仅删除本地 `wp/models/DA3NESTED-GIANT-LARGE-1.1/`，以及 `wp/sd_card/wallpaper/` 下两个名字含 `da3_aligned` 的实验投放副本。不要删除 `wp/models/sharp_2572gikvuh.pt`、`wp/out/` 或 `wp/sd_card/wallpaper/` 下两个原版场景；远端 DA3 备份按需保留。

## 200×200 静态壁纸

见 [壁纸交接](../handoff/wallpaper-storage.md)，新渲染入口 `render_wallpaper_video.py` 直接编码 All-I 视频。主机预览：`python wp/view_3d_wp.py wp/out_200`。

