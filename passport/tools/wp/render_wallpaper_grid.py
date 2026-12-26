"""Render a 2D (nx x ny) parallax view grid and preview orbit from a SHARP 3DGS .ply."""

from __future__ import annotations

import argparse
import json
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import numpy as np
import torch
from PIL import Image

from sharp.utils import camera, gsplat
from sharp.utils.gaussians import load_ply


def make_cropped_intrinsics(
    f_px: float,
    src_wh: tuple[int, int],
    out_wh: tuple[int, int],
    crop_center_norm: tuple[float, float],
    zoom: float,
    device: torch.device,
) -> tuple[torch.Tensor, float]:
    """Build 4x4 OpenCV intrinsics that cover-crop and scale the full scene to out_wh."""
    w_src, h_src = src_wh
    w_out, h_out = out_wh
    base_scale = max(w_out / float(w_src), h_out / float(h_src)) * zoom

    cx_src = (w_src - 1) / 2.0
    cy_src = (h_src - 1) / 2.0
    crop_cx = crop_center_norm[0] * (w_src - 1)
    crop_cy = crop_center_norm[1] * (h_src - 1)

    fx_out = f_px * base_scale
    fy_out = f_px * base_scale
    cx_out = (w_out - 1) / 2.0 + (cx_src - crop_cx) * base_scale
    cy_out = (h_out - 1) / 2.0 + (cy_src - crop_cy) * base_scale

    intrinsics = torch.tensor(
        [
            [fx_out, 0.0, cx_out, 0.0],
            [0.0, fy_out, cy_out, 0.0],
            [0.0, 0.0, 1.0, 0.0],
            [0.0, 0.0, 0.0, 1.0],
        ],
        device=device,
        dtype=torch.float32,
    )
    return intrinsics, base_scale


def render_frame(
    renderer: gsplat.GSplatRenderer,
    gaussians_dev,
    camera_model: camera.PinholeCameraModel,
    out_intrinsics: torch.Tensor,
    out_wh: tuple[int, int],
    eye_pos: torch.Tensor,
    device: torch.device,
) -> tuple[np.ndarray, float]:
    """Render one RGB uint8 HWC frame and return min border alpha."""
    cam_info = camera_model.compute(eye_pos)
    out = renderer(
        gaussians_dev,
        extrinsics=cam_info.extrinsics[None].to(device),
        intrinsics=out_intrinsics[None].to(device),
        image_width=out_wh[0],
        image_height=out_wh[1],
    )
    rgb = (out.color[0].clamp(0.0, 1.0).permute(1, 2, 0) * 255.0).round().to(torch.uint8).cpu().numpy()
    alpha = out.alpha[0, 0]
    min_alpha = float(alpha.min().item())
    return rgb, min_alpha


def main() -> None:
    parser = argparse.ArgumentParser(description="Render 9x9 parallax grid and preview orbit from .ply")
    parser.add_argument("--ply", type=Path, required=True)
    parser.add_argument("--out-dir", type=Path, required=True)
    parser.add_argument("--width", type=int, required=True)
    parser.add_argument("--height", type=int, required=True)
    parser.add_argument("--crop-cx", type=float, default=0.5)
    parser.add_argument("--crop-cy", type=float, default=0.5)
    parser.add_argument("--zoom", type=float, default=1.06)
    parser.add_argument("--max-disparity", type=float, default=0.045)
    parser.add_argument("--grid-nx", type=int, default=9)
    parser.add_argument("--grid-ny", type=int, default=9)
    parser.add_argument("--preview-steps", type=int, default=60)
    parser.add_argument("--max-tilt-deg", type=float, default=25.0)
    args = parser.parse_args()

    if not torch.cuda.is_available():
        raise RuntimeError("CUDA is required for gsplat rendering.")
    device = torch.device("cuda")

    gaussians, metadata = load_ply(args.ply)
    src_w, src_h = int(metadata.resolution_px[0]), int(metadata.resolution_px[1])
    f_px = float(metadata.focal_length_px)
    out_wh = (args.width, args.height)

    src_intrinsics = torch.tensor(
        [
            [f_px, 0.0, (src_w - 1) / 2.0, 0.0],
            [0.0, f_px, (src_h - 1) / 2.0, 0.0],
            [0.0, 0.0, 1.0, 0.0],
            [0.0, 0.0, 0.0, 1.0],
        ],
        device=device,
        dtype=torch.float32,
    )

    tmp_model = camera.PinholeCameraModel(
        gaussians,
        screen_extrinsics=torch.eye(4),
        screen_intrinsics=src_intrinsics,
        screen_resolution_px=(src_w, src_h),
        focus_depth_quantile=0.1,
        min_depth_focus=2.0,
        lookat_mode="point",
    )
    depth_focus = max(tmp_model.min_depth_focus, tmp_model.depth_quantiles.focus)
    dx_norm_px = (args.crop_cx - 0.5) * (src_w - 1)
    dy_norm_px = (args.crop_cy - 0.5) * (src_h - 1)
    lookat_point = (
        float(dx_norm_px / f_px * depth_focus),
        float(dy_norm_px / f_px * depth_focus),
        float(depth_focus),
    )

    camera_model = camera.PinholeCameraModel(
        gaussians,
        screen_extrinsics=torch.eye(4),
        screen_intrinsics=src_intrinsics,
        screen_resolution_px=(src_w, src_h),
        focus_depth_quantile=0.1,
        min_depth_focus=2.0,
        lookat_point=lookat_point,
        lookat_mode="point",
    )

    traj_params = camera.TrajectoryParams(max_disparity=args.max_disparity)
    max_offset_xyz = camera.compute_max_offset(gaussians, traj_params, (src_w, src_h), f_px)
    max_x, max_y = float(max_offset_xyz[0]), float(max_offset_xyz[1])

    out_intrinsics, base_scale = make_cropped_intrinsics(
        f_px, (src_w, src_h), out_wh, (args.crop_cx, args.crop_cy), args.zoom, device
    )
    renderer = gsplat.GSplatRenderer(color_space=metadata.color_space)
    gaussians_dev = gaussians.to(device)

    grid_dir = args.out_dir / "grid_frames"
    prev_dir = args.out_dir / "preview_frames"
    grid_dir.mkdir(parents=True, exist_ok=True)
    prev_dir.mkdir(parents=True, exist_ok=True)

    xs = np.linspace(-max_x, max_x, args.grid_nx)
    ys = np.linspace(-max_y, max_y, args.grid_ny)

    print(
        f"Rendering {args.ply.name}: src={src_w}x{src_h} -> out={args.width}x{args.height}, "
        f"scale={base_scale:.4f}, max_xy=({max_x:.4f}, {max_y:.4f})m, focus={depth_focus:.2f}m"
    )

    min_alpha_all = 1.0
    sample_cells: dict[tuple[int, int], np.ndarray] = {}
    pick_coords = {(0, 0), (args.grid_nx // 2, 0), (args.grid_nx - 1, 0),
                   (0, args.grid_ny // 2), (args.grid_nx // 2, args.grid_ny // 2), (args.grid_nx - 1, args.grid_ny // 2),
                   (0, args.grid_ny - 1), (args.grid_nx // 2, args.grid_ny - 1), (args.grid_nx - 1, args.grid_ny - 1)}

    idx = 0
    save_futures = []
    with ThreadPoolExecutor(max_workers=16) as pool:
        for iy, y in enumerate(ys):
            for ix, x in enumerate(xs):
                eye = torch.tensor([float(x), float(y), 0.0], dtype=torch.float32)
                rgb, min_alpha = render_frame(renderer, gaussians_dev, camera_model, out_intrinsics, out_wh, eye, device)
                min_alpha_all = min(min_alpha_all, min_alpha)
                out_path = grid_dir / f"{idx:04d}.png"
                save_futures.append(pool.submit(Image.fromarray(rgb).save, out_path, compress_level=1))
                if (ix, iy) in pick_coords:
                    sample_cells[(ix, iy)] = rgb
                idx += 1
        for fut in save_futures:
            fut.result()

    # Save 3x3 contact sheet of corners / edges / center
    thumb_w = args.width // 3
    thumb_h = args.height // 3
    sheet = Image.new("RGB", (thumb_w * 3, thumb_h * 3))
    ordered_y = [0, args.grid_ny // 2, args.grid_ny - 1]
    ordered_x = [0, args.grid_nx // 2, args.grid_nx - 1]
    for ry, iy in enumerate(ordered_y):
        for rx, ix in enumerate(ordered_x):
            tile = Image.fromarray(sample_cells[(ix, iy)]).resize((thumb_w, thumb_h), Image.Resampling.LANCZOS)
            sheet.paste(tile, (rx * thumb_w, ry * thumb_h))
    sheet.save(args.out_dir / "contact_sheet_3x3.png")

    # Render smooth orbit preview frames (ellipse around center)
    with ThreadPoolExecutor(max_workers=8) as pool:
        prev_futures = []
        for k, theta in enumerate(np.linspace(0.0, 2.0 * np.pi, args.preview_steps, endpoint=False)):
            eye = torch.tensor([float(max_x * np.sin(theta)), float(max_y * np.cos(theta)), 0.0], dtype=torch.float32)
            rgb, _ = render_frame(renderer, gaussians_dev, camera_model, out_intrinsics, out_wh, eye, device)
            prev_futures.append(pool.submit(Image.fromarray(rgb).save, prev_dir / f"{k:04d}.png", compress_level=1))
        for fut in prev_futures:
            fut.result()

    meta = {
        "type": "static_grid",
        "orientation": "portrait" if args.height > args.width else "landscape",
        "width": args.width,
        "height": args.height,
        "grid_nx": args.grid_nx,
        "grid_ny": args.grid_ny,
        "center_idx": (args.grid_ny // 2) * args.grid_nx + (args.grid_nx // 2),
        "max_tilt_deg": args.max_tilt_deg,
        "fps": 30,
        "source_resolution": [src_w, src_h],
        "crop_center_norm": [args.crop_cx, args.crop_cy],
        "zoom": args.zoom,
        "max_disparity": args.max_disparity,
        "min_alpha": round(min_alpha_all, 4),
    }
    (args.out_dir / "meta.json").write_text(json.dumps(meta, indent=2), encoding="utf-8")
    print(f"Done: {idx} grid frames + {args.preview_steps} preview frames, min_alpha={min_alpha_all:.4f}")


if __name__ == "__main__":
    main()
