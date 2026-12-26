# Takagi 动态壁纸模型实验交接（2026-12-23）

本轮完成候选模型推理、整体视频渲染、人物轮廓与漏发丝修正，并将成果拉回 Windows。固件及 PCB 未修改。

## 最终交付

- [成品循环预览](../wp/dynamic/takagi/final-v2/vits_sweep.mp4)，432×768，24 fps，124 帧，约 5.17 秒。
- [左/中/右视角对比](../wp/dynamic/takagi/final-v2/vits_compare.mp4)。
- [5×5 All-I 网格](../wp/dynamic/takagi/final-v2/vits_grid5.mp4) 和 [元数据](../wp/dynamic/takagi/final-v2/vits_grid5.json)。3100 个关键帧，57.02 MiB，SHA-256 `12abdb7e359c584078bce1b208764480212e6eeaa5d44b29f3db8b4b93ada1eb`。本地与远端一致。
- [MoVieS 实际重建对比](../wp/dynamic/takagi/movies-test/movies_compare.mp4)，可见明显重影，作为候选实验记录。
- [详细实验与指标](../wp/dynamic/takagi/RESEARCH.md)，含权重位置、VDA Small/Base/Large、高分辨率 Large、DepthCrafter、MoVieS 实验及已知效果问题。

## 复现

Windows 工作区 `<repo>/`，远端 `build-host:~/passport_prj/`。模型权重已验证并保存在 `wp/models`，源码在 `upstream/{Video-Depth-Anything,sam2,DepthCrafter,MoVieS}`。现有 GPU 是 RTX 3080 20GB，Python 使用独立的现存 da3 环境和项目内依赖目录。

```bash
cd ~/passport_prj
PYTHONPATH=$PWD/wp/dynamic/python-deps \
  ~/miniconda3/envs/da3/bin/python -u wp/dynamic/render_video_parallax.py \
  --source wp/dynamic/takagi/source.mp4 \
  --out wp/dynamic/takagi/final-v2 \
  --models vits --grid 5 --strength 20 --sky-matte --no-temp-files
```

默认通过内存与 FFmpeg 管道直接编码，`--cache` 才允许压缩 mask/depth 数组缓存。`--sky-matte` 是本素材的蓝白天空/棕黑发丝特化，通用素材不要默认开启。四个候选比较目录、前一轮 `final-v1` 与 MoVieS 结果保留。

## 下一步

待用户视觉验收并决定路线。当前首选 VDA Small + SAM2 的小幅 2.5D 视差。MoVieS 原生 24 个时间点稀疏试验中心 PSNR 13.33 dB，存在明显形变和重影，暂不作为交付。最终网格第三方 MP4 已核验 3100/3100 全关键帧，但动态网格时间维度尚未进入固件。需在现有壁纸管理器兼容格式中新增 time_frames/timeline_fps/packing，将姿态索引与单调播放时钟分离，并评估随机 seek 及连续读取成本；现有静态 grid 兼容必须保持。后续板端分辨率依现有实际桌面配置决定。

## Windows 交互预览

运行 `python wp/view_dynamic_wp.py` 默认打开 final-v2；可以传入多个带同名 JSON 的网格 MP4，Tab 切换。鼠标拖动或 WASD 控制姿态，Space 自动巡视，P 暂停，[ / ] 逐帧，R 回中。采用单调时钟推进时间轴和按需随机解码，无临时帧文件。`--check` 可测试读帧。

## 正式固件接入

用户已将目标密度调整为 20×20，交付见 [壁纸存储与加载](wallpaper-storage.md#视频动态壁纸-2020)。正式 49600 帧单 All-I 文件已经放置 G:，新版 rev1/rev2 固件已构建并核对，尚未烧入。
