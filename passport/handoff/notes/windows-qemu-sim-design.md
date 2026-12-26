# Windows 桌面通行证模拟器技术设计方案（方案 B + 原生 QEMU ARM）

> 状态：设计定稿，待确认启动 Milestone 1 实施。  
> 参考硬件：[ref](file:///<local-user-path>)（六视图照片 + EasyEDA Pro `3D_PCB1_5_2026-12-25.zip`）。

## 1. 目标与边界
- **平台**：Windows 原生桌面程序（MSVC 2022 + CMake，`SDL2 + GLAD/OpenGL 3.3 + Dear ImGui + miniaudio (WASAPI)`）。
- **执行引擎**：原生 `qemu-system-arm` 运行未经修改的 **ARM musl 二进制**（`app_360`、`sonix_music-v23`、`emulator-v3`、`image_viewer-v2`、`ebook_reader-v2`、`recorder-v19`、`wallpaper_3d-v7`、`imu_cube-v11`、`quick_start`）。
- **3D 视图**：一期采用参数化几何体（匹配实测 PCB 包围盒 `50.50 × 99.98 × 6.64 mm` 与六视图外壳/按键/接口布局）；后续可导入 Blender 4.5 减面后的真实 `3D_PCB1_5_2026-12-25.obj`。屏幕区域仅作朝向状态参考，不贴实时画面。
- **SD 根目录**：启动参数 `--sd-root <DIR>`，自动挂载读写并支持双向同步（`.sav`、即时存档、`config.ini`、`passport-imu.cal`）。

## 2. 现有代码硬件接口盘点（关键约束）
| 子系统 | 现有代码路径与关键要求 |
|---|---|
| DRM 显示 | `hal/src/hal_display.c`：需要最多 **4 个 plane**（VIDEO/OVERLAY/UI/extra），支持 `RGB565`/`ARGB1555`/`ARGB8888`、`zpos`、`alpha`（`0..0xFFFF`）、`drmWaitVBlank` 与原子提交。 |
| 按键输入 | `hal/src/hal_input.c` + `firmware/passport-screen.c`：`passport-screen` 强制要求 **`id.bustype == BUS_HOST`** 且同时包含 `KEY_0` 与 `KEY_4` 能力位，短按 `<600ms` 切换 `/sys/class/backlight/backlight/bl_power`（`"0\n"`/`"4\n"`）。 |
| 音频设备 | `applications/common/epass_storage/epass_audio_device.h`：按 `/proc/asound/cards` 子串 **`"Passport-TAC5242"`** 查找声卡；`sonix_music` 与 `emulator` 会直调 `SNDRV_PCM_IOCTL_WRITEI_FRAMES`（`sonix_music` 先试 `S24_LE` 再回退 `S16_LE`）。 |
| 6 轴 IMU | `applications/common/epass_motion/sensor.c`：扫描 `/sys/bus/iio/devices` 下的 `"lsm6ds3tr-c_accel"` 与 `"lsm6ds3tr-c_gyro"`；若存在 `passport_motion_raw` 节点则走单行原子快读 `"%d %d %d %d %d %d\n"`。坐标系转换：`sensor_to_board(v) = (-v.y, v.x, v.z)`，逆变换 **`board_to_sensor(b) = (b.y, -b.x, b.z)`**。 |
| 持久化路径 | `/sd`（`vfat`）、`/data/passport-imu.cal` → `/etc/passport-imu.cal` → `/sd/.passport-imu.cal`。 |
| 硬件解码 | `video_player-v13` 依赖全志 `cedrus` V4L2 Request API + `cedrus-rotate` + `MB32_NV12`，QEMU 无精确模型。 |

## 3. QEMU ARM 架构与桥接方案
- **机型**：`qemu-system-arm -M virt -cpu cortex-a15 -m 512M -accel tcg -nographic -display none`
  - 启用 `CONFIG_AEABI=y`、`CONFIG_SWP_EMULATE=y`、`CONFIG_ARM_VFP=y`、`virtio-mmio`、`virtio-console`、`virtio-blk`、`uinput`。
  - 使用独立精简 QEMU 内核 + 现有 rootfs（将 `S18passport-hw` 替换为加载虚拟驱动模块 + 启动 `/usr/sbin/passport-sim-agent`）。
- **通信通道**：4 条 `virtio-serial` 映射至 Windows 本机回环 TCP（`127.0.0.1:<port>`），统一帧头 `[u32 magic][u16 type][u16 flags][u32 len][payload]`：
  1. **显示（`sim.fb`）**：自定义轻量内核模块 **`passport_sim_drm.ko`**（~300 行：1 CRTC `360×640`、3 planes 支持 `RGB565`/`ARGB1555`/`ARGB8888`/`zpos`/`alpha`、hrtimer vblank、backlight 节点）→ 仅脏帧发送 XRGB8888 → 宿主 `glTexSubImage2D`。*（不选 `virtio-gpu` 因仅 1 主 plane；不选 Linux 5.4 `vkms` 因缺 overlay/alpha/zpos/RGB565。）*
  2. **按键（`sim.ctrl`）**：宿主键盘 `1/2/3/4/5` 与左侧实体按键叠加层 → agent 通过 `uinput`（**`BUS_HOST`**）注入 `KEY_0..4`（`FEL` 为模式指示/切换开关）。
  3. **音频（`sim.audio`）**：自定义 ALSA 模块 **`passport_sim_audio.ko`** 注册卡名 **`"Passport-TAC5242"`**（`PCM_OUT` + `PCM_IN` `48kHz S16_LE 2ch`）→ 原始 PCM 流 → 宿主 **`miniaudio` (WASAPI)** 环形缓冲（~32–48ms 抖动缓冲），彻底规避 QEMU `-audiodev` 卡顿与声卡名不匹配问题。
  4. **IMU（`sim.imu`）**：自定义 IIO 驱动 **`passport_sim_imu.ko`**（~150 行：暴露 `lsm6ds3tr-c_accel`/`gyro` 与 `passport_motion_raw`）← 宿主按 100Hz 将 3D 四元数与角速度经 `board_to_sensor` 转为 `s16` LSB 计数（可选噪声/零偏注入）。
  5. **SD 根目录（`--sd-root <DIR>`）**：采用 **`virtio-blk` FAT32 镜像 `sd.img`**（启动前从 `--sd-root` 生成，退出或点击 `Sync SD` 时回写变更）。避开 Windows QEMU 缺少 `9p/virtiofs` 及 `vvfat` 写损坏风险，完全贴近真机 `vfat` 行为。
  6. **`/data` 持久化**：挂载小型可写 `ext4` virtio-blk 镜像，确保 `/data/passport-imu.cal` 等跨重启保留。

## 4. 现实权衡说明
- **优势**：真跑未改动 ARM musl 二进制、真实 `evdev` 与 `musl` 动态库语义（可复现类似 QuickNES 切核心无声的真机专属问题），真 WASAPI 音频。
- **冷启动**：约 2–5 秒（可后续加 snapshot/快速重置）。
- **性能**：LVGL UI、`ebook_reader`、`image_viewer`、`sonix_music`、`recorder`、`imu_cube` 及模拟器 GB/NES 表现良好；GBA（`gpsp`）与软件 H.264 取决于宿主机单核 TCG 速度。
- **CedarX VE**：一期 `video_player-v13` 优雅提示无硬件解码器（UI/菜单/列表可测），后续可按需加虚拟 V4L2 → 宿主 FFmpeg 回退。

## 5. 双栏界面与 3D 参考模型规格
- **实测物理尺寸（EasyEDA Pro OBJ）**：`50.50 × 99.98 × 6.64 mm`（243,951 顶点 / 363,452 面）。
- **六视图特征**：
  - 正面：银色 CNC 铝壳、四角内六角螺丝、顶部挂绳孔、内凹 `360×640` 黑边玻璃屏、右上侧倒角缺口。
  - 左侧（自上而下）：`KEY_1` → `KEY_2` → `KEY_3` → `KEY_4` → `FEL` → `TF-Card` 卡槽 → `PWR`。
  - 底部（屏幕朝上从左到右）：3.5mm 耳机孔、USB-C、2×5 排针。
  - 背面：哑光黑 PCB 丝印（`EPA-V06_Tao_Edit`、`-1-..-4-`、`FEL`、`TF-Card`、`PWR`、底部排针定义）。
- **左栏（画面 + 按键叠加）**：按 [quick_start/src/ui/ui.c](file:///<repo>/upstream/epass-applications/applications/quick_start/src/ui/ui.c#L196-L239) 坐标布置 `1`(`KEY_1` 顶角)、`2`(`KEY_2` y=34)、`3`(`KEY_3` y=127)、`4`(`KEY_4` y=220)、`FEL`(y=313)、`TF-Card`(y=451)、`5`(`KEY_0/PWR` y=584)；底部状态条显示 QEMU 状态、FPS、音频缓冲、背光状态与 `Sync SD`。
- **右栏（3D 姿态控制）**：OpenGL FBO 视口，左键 Arcball 拖拽旋转、滚轮缩放、右键平移；提供 **`一键回正`**、平放/竖持/横屏/±15°/背面预设姿态、回弹开关、噪声/零偏开关、板级/传感器坐标轴切换，以及四元数 / 欧拉角 / 板级物理量 / 原始 `s16` 读数。

## 6. 本机环境与分阶段路线
- **已就绪**：MSVC 2022 Community、LLVM Clang、CMake、Git、Python 3.11、Blender 4.5。
- **待安装**：Windows 版 `qemu-system-arm`（`winget install SoftwareFreedomConservancy.QEMU`）；C/C++ 依赖通过 CMake `FetchContent` 引入（`SDL2`、`GLAD`、`Dear ImGui`、`miniaudio`、`glm`），无需预装 `vcpkg`。
- **里程碑**：
  1. **M1**：搭建 `tools/passport_sim/` 桌面壳子（MSVC + SDL2 + OpenGL 3.3 + ImGui + miniaudio）、左栏占位屏 + `1..5` 布局按键、右栏参数化 3D 板子与 Arcball/回正/IMU 遥测。
  2. **M2**：构建 QEMU `virt` 内核 + `passport_sim_drm.ko` + `passport-sim-agent`（`uinput` `BUS_HOST` + FB 传输），跑通真实 `app_360`、`quick_start`、`ebook_reader-v2`、`emulator-v3`（无声阶段）。
  3. **M3**：接入 `passport_sim_audio.ko`（`Passport-TAC5242` ↔ `miniaudio` WASAPI）、`passport_sim_imu.ko`（`lsm6ds3tr-c` + `passport_motion_raw`）及 `--sd-root` ↔ `sd.img` FAT32 双向同步，完整验收 `sonix_music`、`emulator`、`recorder`、`imu_cube`、`wallpaper_3d`、`image_viewer`。
  4. **M4**：用 Blender 4.5 减面导入真实 `3D_PCB1_5_2026-12-25.obj`（可选切换），补充协议/坐标变换单测与快速快照重置。
