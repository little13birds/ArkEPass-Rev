# v7.3 壁纸存储与加载

本地源码阶段。rev1 / rev2 共用。壁纸管理应用包升至 wallpaper_3d-v6，保留原 UUID，避免持久化层旧程序覆盖新版。未更新整机镜像或设备。

## 主页与管理应用

- 主页干员列表保留原生短按 3 切换、长按 3 排序、刷新及主菜单。检测到内置管理器时，底部增加“壁纸管理”。从第一项向前可直达。应用列表也可进入。
- 管理器按原生排序打开并聚焦当前素材。1/2 移动，普通视频短按 3 询问设为桌面。视差包短按 3 预览，首次预览才校准，3/4 可跳过。在列表长按 4 可直接为原生包打开确认框，3 确认并退出，4 取消。长按 3 刷新并尽量保留焦点。旧裸 MP4 只可预览。
- 管理器内切换预览跳过普通视频。预览中保留原版长按 4 调整灵敏度、长按 3 旋转和短按 4 隐藏 HUD／返回。返回列表后才可设为桌面。只退出或取消时保留原先壁纸。
- 桌面启动前台应用后会退出。内置管理器两条启动路径都使用 /tmp/passport-wallpaper-v1 传递当前 UUID 与顺序。管理器只提交选择意图，PRTS 重启后按重新扫描的有效列表解析 UUID，目标已移除则回到原壁纸。临时文件只消费一次。原生手选和管理器确认保存到 /root/epass_wallpaper，自动轮换和 IPC 切换不重写。没有改动轮换模式、间隔或 epass_oporder.txt。
- 只在已匹配的内置管理器上开放应用操作。普通视频由桌面播放，管理器无普通视频解码预览。桌面重新检查包含转场和叠加内容的完整包，解析未通过的包不会成为新的默认。

## 放置与加载

- 官方格式继续使用 `/assets/<目录>/epconfig.json` 和 `/sd/assets/<目录>/epconfig.json`。默认将用户素材放在 SD 卡。两个位置出现相同 UUID 时先加载的有效包优先，系统盘在前。改目录名无需重置偏好。不同作品应使用不同 UUID。
- 官方 v1 / v2 普通视频仍通过桌面播放。管理器使用同一解析器列出视频与视差包，只预览可逐帧定位的视差包。加载时核对网格总帧数和同步帧标记。旧 `/sd/wallpaper` 的 MP4、同名 JSON、子目录 meta.json 和旧候选路径继续供独立预览使用，无需搬移。
- 目录扫描只读取清单并检查媒体文件。进入播放后才打开解码器。预览清单限制为 1 MiB，原生视频和独立音轨完整路径最多 127 字节。普通素材的入场动画、叠加和转场仍由原系统处理。
- `loop.audio` 省略时静音。普通视频可用 true 启用内嵌 AAC。普通视频和网格都可以用下例的独立 AAC 音轨。网格由姿态选择帧，无连续播放时间轴，忽略内嵌音轨。缺失或无法解码的音轨回退静音。独立应用仍为无声预览。

示例包使用 41 × 41 个关键帧，实际制作请换用独立 UUID。

```json
{
  "version": 2,
  "uuid": "93008f43-df76-4072-8c63-20b195af191d",
  "name": "示例",
  "screen": "360x640",
  "loop": {
    "file": "grid.mp4",
    "view_grid": {
      "columns": 41, "rows": 41, "center": 840,
      "tilt_deg": 20, "rotated_clockwise": true,
      "recenter": 1, "sensitivity": 1
    },
    "audio": {"file": "ambient.m4a"}
  }
}
```

## 偏好与边界

回正 0–5 默认 1，灵敏度 0–2 默认 1。独立应用经 epass_replace_file 保存到 `/sd/.passport-wp-<小写UUID>`。V2 存储相对包默认值的覆盖掩码及 UUID，损坏时回退。桌面每次启动网格播放时重读，无逐帧文件访问。普通轮换和原生排序保持由 PRTS 管理。旧散装素材保留 V1 路径哈希和原路径核验。旧散装文件与新包没有可靠的一一对应关系，不自动迁移。

`rotated_clockwise` 只转换姿态轴。独立预览手动旋转保留在预览端，不改变桌面视频像素方向。现有横、纵两份桌面样片均已编码为 360×640。

## 构建与检验

- 同步整个 `upstream/epass-applications/applications/wallpaper_3d`（含 vendor/cjson 和 src/asset），以及 `firmware/build-nand.sh`、`firmware/prts-wallpaper-assets.patch`、`firmware/prts-wallpaper-manager.patch` 和现有 common/epass_storage。桌面链接自己的 cJSON，独立应用所带副本来自 drm_app_neo da86dacb，保留原许可。
- 根目录运行 `python firmware/test-wallpaper.py`。使用隔离目录和主机 C 编译器，Windows 默认使用本地 Zig。覆盖重复 UUID、旧目录、音频缺失、非法网格及越界路径、用户偏好重读和损坏回退。有本地样片时额外读取官方默认包和四个实际样本。
- 本地已核对 ARM926EJ-S 对象编译以及 360/720 桌面配置。使用锁定版 da86dacb 和本地 build/applist-review/key_enc_evdev.c 复放构建补丁两次通过。纯上游按键驱动缺少 queue_push，原 prts-screen.patch 依赖已改过的驱动。后续沿用现有构建树，若从零重建，需先恢复匹配的按键驱动及其依赖。
- 列表界面已补充素材音轨与异常包状态：显示 `当前`/`当前·缺音`、`3D`/`3D·音`/`3D·缺音`、`视频`/`视频·音`/`视频·缺音`、`仅预览` 徽章，底部提示跳过无效包数量（`invalid_packages`）与缺音静音警告；`test-wallpaper.py` 已覆盖 `invalid_packages`、`duplicate_packages`、`has_audio`、`missing_audio`。
- 尚未整机链接和实测。下一轮在独立应用改回正与灵敏度，退回后重新启动该桌面壁纸，换目录、重启再确认。检查同 UUID 更新、旧版裸 MP4 预览、普通视频内嵌 AAC、横纵网格独立音轨与缺失音轨。从主页和应用列表分别打开，实测取消、确认、素材移除、重启恢复、自动轮换和排序。主机测试使用普通写文件替代 Linux 的原子文件替换，验证 UUID 传递及恢复逻辑，不代表已验证断电安全。
- **2026-12-21 Rev1 已完成整机打包与传输**：`a3.0-rc2-rev1-nand-apps-20261222-012750`（含 `wallpaper_3d-v6`、`sonix_music-v15`、`recorder-v11`、`imu_cube-v11`、`video_player-v10` 及 `/root/app_{360,720}` 桌面补丁），前台窗口烧录成功、跳过回读、保留 `data`（日志见 `releases/custom/a3.0-rc2-rev1-nand-apps-20261222-012750/flash-rev1.log`）；待实机验收。

## 静态壁纸 200×200 网格（2026-12-23）

在 RTX 3080 20GB 上以原始 SHARP PLY（`wp/out/try_thin.ply`、`try_wide.ply`）为输入，两张并行渲染。新增 `wp/render_wallpaper_video.py`，一次批量渲染 8 视角并用有界队列与 FFmpeg libx264 编码线程并行，保留旧的裁剪中心、视差、±20°、432×768 / 768×432 等参数。每张 40000 帧，间距 40°/199≈0.201°，所有帧为独立关键帧。中心为 20100（偶数网格最近中心位置），顺序 `iy * columns + ix`。

| 输出 | 渲染编码耗时 | 吞吐 | 文件大小 | 峰值显存 |
| --- | ---: | ---: | ---: | ---: |
| `wp/out_200/try_thin_9x16/try_thin_9x16_grid.mp4` | 161.0 s | 248.43 FPS | 1738.88 MiB | 1.40 GiB |
| `wp/out_200/try_wide_16x9/try_wide_16x9_grid.mp4` | 178.6 s | 223.91 FPS | 1626.40 MiB | 1.65 GiB |

两者同目录附有 `meta.json`，原 41×41 网格保留。远端与本机视频 SHA-256 一致，分别 `1e005012f6da1fe416ab1ba24e017a72f09921e1306cd3c7a927d0bf75e2ed04` 与 `3ddc6203eeeafbe412828f91638a54e952dbf22933218051c617c5bd750d8207`。测试基准视频已清理，输出目录只有最终 MP4 + JSON。静态主机预览 `python wp/view_3d_wp.py wp/out_200`，现在按需解码，以最多 16 帧的缓存替代一次性加载全部图片，首/中/尾视角均测试通过。

固件 `wallpaper_3d/src/asset/wp_asset.c` 去除固定 64×64 网格上限，按配置计算帧数，仅保留整数乘积、中心越界保护；旧散装 `wp_library.c` 同样按整数可表示范围验证。设备打开正式包时仍核对实际 MP4 样本数量和同步帧。新增桌面 `firmware/prts-mp4-large-file.patch` 并接入 `build-nand.sh`，播放器应用使用同一 MP4 demux 实现，64 位文件偏移，通过 pread 读取 moov 和单个 AU，避免整体映射 1.6–1.8GB 文件。主机两份 demux 均实际验证了 40000 帧、全关键帧以及首/中/尾位置读取，最大 AU 118113/100705 字节。主机目录测试覆盖 200×200、中心越界及乘法溢出，ARM 对象与 wallpaper_3d、video_player、app_360、app_720 均已编译链接成功。尚未构建 NAND 镜像或实板验证。

## 视频动态壁纸 20×20（2026-12-23）

用户取消 200×200 动态版本，改为 20×20 以控制容量和复杂度。已停止 200×200 的后台任务并清理其三个未完成分片。曾用 40 个视角测得 GOP4/CRF32 的 200×200 外推约 17.8GB，三路并行速度约 980 FPS、预计约 84 分钟；本轮正式版改为单文件 All-I，不使用该分片/GOP 实验。

正式素材 `wp/dynamic/takagi/dense-20/grid_0000.mp4`，432×768，24fps，原始循环 124 帧/约 5.17 秒，每个视角 124 帧连续排列，400 个视角，49600 个关键帧，中心视角 210，倾角 ±12°，20px 视差。GPU 批量时间帧渲染、GPU YUV420 转换与有界编码队列并行，CRF19，74.09 秒完成 898.65 MiB。SHA-256 `f43c21f9f2d98ded4b365d257f4cd1638930299472384efe6a5afda15bc7149a`，服务器、本地及 SD 一致。无音频、无逐帧图片或帧缓存。复现：

```bash
cd ~/passport_prj
PYTHONPATH=$PWD/wp/dynamic/python-deps ~/miniconda3/envs/da3/bin/python -u wp/dynamic/render_dense_dynamic.py \
  --source wp/dynamic/takagi/source.mp4 --out wp/dynamic/takagi/dense-20 \
  --grid 20 --gop 1 --quality 19 --views-per-shard 400 --threads 16 --jobs 1
```

新增 JSON `loop.view_grid` 可选 `time_frames`、`timeline_fps`、`packing: "view_major"`。`sample = view * time_frames + floor(elapsed_ms * timeline_fps / 1000) % time_frames`，`view = iy * columns + ix`。旧静态模式仍按 `view` 索引。声明动态网格时加载校验乘积、中心视角、视频帧总数及全部同步帧。共享函数位于 `wp_asset.c`，桌面补丁 `firmware/prts-wallpaper-dynamic.patch`（build-nand.sh 自动应用），独立管理器也支持动态预览。每个时间刻度最多提交一帧，始终使用最近姿态；落后时跳过过期时间帧，IMU 离线也保持时间轴循环。不附带音轨，今后若支持音频应优先采用独立单份轨道并以同一时间轴对齐。主机 `view_dynamic_wp.py` 默认此新成品，鼠标/WASD 调节姿态。

主机测试核验实际 49600 个 All-I 样本及首、中、尾视角在 0/42/5166/5167 ms 的读取与回绕，最大 AU 43101 字节。正式素材配置使用独立新 UUID `36a8d608-ffa0-5792-8e6e-e48d28caa864`。SD 上 `G:/assets/takagi_dynamic/` 已完成复制及校验。200×200 静态壁纸也整理了两份原生 360×640 输出，横向版本先顺时针旋转再编码，保留姿态轴映射。放入 `G:/assets/grid_portrait_200/` 与 `G:/assets/grid_landscape_200/`，原 41×41 及普通 Takagi 壁纸仍保留。G: 剩余约 24.53 GB。

最终固件已构建、拉回主机和 SHA-256 核对：
- `releases/custom/a3.0-rc2-rev1-nand-apps-20261223-053622/`
- `releases/custom/a3.0-rc2-rev2-nand-apps-20261223-053632/`

整机包包含 wallpaper_3d-v7 及本轮新桌面二进制。未烧录，待用户指定板型和进入 FEL。测试重点：打开 Takagi · 动态3D，静置确认动画自动循环，倾斜时动画时间不重置，退出/重新进入以及设为桌面后播放，观察抖动与实际帧率；另测试 200×200 横/纵静态网格及原有 41×41、普通视频和带音频旧壁纸。动态壁纸尚未通过实体设备性能验收。

## SD 素材清理与伊蕾娜独立音轨（2026-12-23）

从 G:/assets 移除 `piano_embedded`、`piano_external`、`grid_portrait`、`grid_landscape`，复制并逐文件 SHA-256 校验后归档到 `wp/retired-sd-assets-20261223/`。保留 200×200 横/纵静态网格、20×20 Takagi 动态网格、普通 Takagi 和四份原版干员包。

Wallpaper Engine Workshop 3025975631 的 `scene.pkg` 为 PKGV0024、18 个目录条目的容器。已按目录偏移及长度校验并提取唯一 MP3 音轨，场景配置 playbackmode=loop、volume=0.7，曲目为《魔女之旅》OP《リテラチュア》。原 432×768 24 FPS 9.375 秒 H.264 视频保持，音轨转换为 AAC-LC 48kHz 双声道 128kbps，时长 182.305 秒，保留原场景 0.7 音量及作者声明。`wp/dynamic/elaina/` 是新完成的 V2 素材包，`loop.audio.file = ambient.m4a`，音乐独立循环。已复制到 G:/assets/elaina 并完整解码音视频检查通过。桌面原程序可独立播放此音轨，无需新固件。

自制素材 Takagi、Takagi 动态3D、伊蕾娜、200×200 竖/横静态网格均从实际壁纸帧选择人物区域生成 256×256 PNG 图标；横向网格缩略图旋回正常方向。G:/assets 剩余 9 个包，逐个核对 epconfig.json 的图标、视频及可选音轨路径均存在。
