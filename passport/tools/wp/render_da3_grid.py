"""Run Depth-Anything-3 single-image 3DGS inference and render 41x41 parallax grid."""

from __future__ import annotations

import argparse
import json
from concurrent.futures import ThreadPoolExecutor
from math import isqrt
from pathlib import Path

import numpy as np
import torch
from einops import rearrange
from gsplat import rasterization
from PIL import Image

from depth_anything_3.api import DepthAnything3
from depth_anything_3.utils.geometry import affine_inverse, as_homogeneous


def build_lookat_c2w(eye_cam: torch.Tensor, target_cam: torch.Tensor) -> torch.Tensor:
    """OpenCV camera-to-world (X right, Y down, Z forward) in base camera space."""
    up = torch.tensor([0.0, -1.0, 0.0], device=eye_cam.device, dtype=torch.float32)
    front = target_cam - eye_cam
    front = front / front.norm().clamp(min=1e-6)
    right = torch.cross(front, up, dim=-1)
    right = right / right.norm().clamp(min=1e-6)
    down = torch.cross(front, right, dim=-1)
    mat = torch.eye(4, device=eye_cam.device, dtype=torch.float32)
    mat[:3, :3] = torch.stack([right, down, front], dim=-1)
    mat[:3, 3] = eye_cam
    return mat


def make_cropped_K(
    intrinsics_3x3: torch.Tensor,
    src_wh: tuple[int, int],
    out_wh: tuple[int, int],
    crop_cx_norm: float,
    crop_cy_norm: float,
    zoom: float,
) -> tuple[torch.Tensor, float]:
    w_src, h_src = src_wh
    w_out, h_out = out_wh
    base_scale = max(w_out / float(w_src), h_out / float(h_src)) * zoom

    fx_src = float(intrinsics_3x3[0, 0].item())
    fy_src = float(intrinsics_3x3[1, 1].item())
    cx_src = float(intrinsics_3x3[0, 2].item())
    cy_src = float(intrinsics_3x3[1, 2].item())

    crop_cx = crop_cx_norm * (w_src - 1)
    crop_cy = crop_cy_norm * (h_src - 1)

    K = torch.tensor(
        [
            [fx_src * base_scale, 0.0, (w_out - 1) / 2.0 + (cx_src - crop_cx) * base_scale],
            [0.0, fy_src * base_scale, (h_out - 1) / 2.0 + (cy_src - crop_cy) * base_scale],
            [0.0, 0.0, 1.0],
        ],
        device=intrinsics_3x3.device,
        dtype=torch.float32,
    )
    return K, base_scale


def save_depth_vis(depth: np.ndarray, out_path: Path) -> None:
    d = depth.astype(np.float32)
    valid = np.isfinite(d) & (d > 0)
    if not np.any(valid):
        return
    inv = np.zeros_like(d)
    inv[valid] = 1.0 / np.clip(d[valid], 1e-3, None)
    lo, hi = np.percentile(inv[valid], [2, 98])
    norm = np.clip((inv - lo) / max(hi - lo, 1e-6), 0.0, 1.0)
    gray = (norm * 255.0).round().astype(np.uint8)
    Image.fromarray(gray, mode="L").save(out_path)


def main() -> None:
    parser = argparse.ArgumentParser(description="DA3 single-image 3DGS parallax grid renderer")
    parser.add_argument("--image", type=Path, required=True)
    parser.add_argument("--model-dir", type=Path, required=True)
    parser.add_argument("--out-dir", type=Path, required=True)
    parser.add_argument("--width", type=int, required=True)
    parser.add_argument("--height", type=int, required=True)
    parser.add_argument("--process-res", type=int, default=896)
    parser.add_argument("--crop-cx", type=float, default=0.5)
    parser.add_argument("--crop-cy", type=float, default=0.5)
    parser.add_argument("--zoom", type=float, default=1.06)
    parser.add_argument("--max-disparity", type=float, default=0.042)
    parser.add_argument("--grid-nx", type=int, default=41)
    parser.add_argument("--grid-ny", type=int, default=41)
    parser.add_argument("--preview-steps", type=int, default=60)
    parser.add_argument("--max-tilt-deg", type=float, default=20.0)
    args = parser.parse_args()

    device = torch.device("cuda")
    model = DepthAnything3.from_pretrained(str(args.model_dir)).to(device)
    model.eval()

    prediction = model.inference(
        [str(args.image)],
        process_res=args.process_res,
        process_res_method="upper_bound_resize",
        infer_gs=True,
    )

    h_src, w_src = prediction.depth.shape[-2:]
    gs = prediction.gaussians
    assert gs is not None, "Model did not return 3D Gaussians (check infer_gs=True & giant model)."

    # Extract scene Gaussians (batch=0)
    means = gs.means[0].to(device=device, dtype=torch.float32)
    quats = gs.rotations[0].to(device=device, dtype=torch.float32)
    scales = gs.scales[0].to(device=device, dtype=torch.float32)
    opacities = gs.opacities[0].to(device=device, dtype=torch.float32)
    harmonics = gs.harmonics[0].to(device=device, dtype=torch.float32)  # [N, 3, d_sh]
    d_sh = harmonics.shape[-1]
    sh_degree = isqrt(d_sh) - 1
    colors_sh = rearrange(harmonics, "g xyz n -> g n xyz").contiguous()

    # Camera pose & intrinsics in GS world space
    ext = torch.from_numpy(prediction.extrinsics[0]).to(device=device, dtype=torch.float32)
    if ext.shape == (3, 4):
        ext = as_homogeneous(ext[None])[0]
    if prediction.is_metric and prediction.scale_factor is not None:
        ext = ext.clone()
        ext[:3, 3] /= float(prediction.scale_factor)
    c2w_base = affine_inverse(ext[None])[0]
    intr_src = torch.from_numpy(prediction.intrinsics[0]).to(device=device, dtype=torch.float32)

    fx_src = float(intr_src[0, 0].item())
    fy_src = float(intr_src[1, 1].item())
    eq35_mm = 36.0 * fx_src / max(float(w_src), float(h_src))
    print(
        f"DA3 {args.image.name}: src={w_src}x{h_src}, fx={fx_src:.1f}, fy={fy_src:.1f} "
        f"(equiv35={eq35_mm:.1f}mm), gaussians={means.shape[0]}, sh_deg={sh_degree}"
    )

    # Transform means to base camera space to compute depth quantiles & offset
    pts_cam = (means @ ext[:3, :3].T) + ext[:3, 3]
    z_vals = pts_cam[:, 2]
    z_pos = z_vals[z_vals > 1e-3]
    q_min, q_focus, q_max = torch.quantile(
        z_pos.cpu(), torch.tensor([0.005, 0.12, 0.99])
    ).tolist()
    depth_focus = max(float(q_focus), 0.5)
    min_depth = max(float(q_min), 0.25)

    diag_norm = float(np.sqrt((w_src / fx_src) ** 2 + (h_src / fy_src) ** 2))
    max_lat = args.max_disparity * diag_norm * min_depth
    print(f"  depth quantiles: min={min_depth:.3f}, focus={depth_focus:.3f}, max={q_max:.3f}, max_xy={max_lat:.4f}")

    K_out, base_scale = make_cropped_K(
        intr_src, (w_src, h_src), (args.width, args.height), args.crop_cx, args.crop_cy, args.zoom
    )

    dx_px = (args.crop_cx - 0.5) * (w_src - 1)
    dy_px = (args.crop_cy - 0.5) * (h_src - 1)
    target_cam = torch.tensor(
        [dx_px / fx_src * depth_focus, dy_px / fy_src * depth_focus, depth_focus],
        device=device,
        dtype=torch.float32,
    )

    grid_dir = args.out_dir / "grid_frames"
    prev_dir = args.out_dir / "preview_frames"
    grid_dir.mkdir(parents=True, exist_ok=True)
    prev_dir.mkdir(parents=True, exist_ok=True)
    save_depth_vis(prediction.depth[0], args.out_dir / "depth_vis.png")

    bg = torch.zeros((1, 3), device=device, dtype=torch.float32)

    def render_at(x: float, y: float) -> tuple[np.ndarray, float]:
        eye_cam = torch.tensor([x, y, 0.0], device=device, dtype=torch.float32)
        rel_c2w = build_lookat_c2w(eye_cam, target_cam)
        world_c2w = c2w_base @ rel_c2w
        viewmat = affine_inverse(world_c2w[None])  # [1, 4, 4]
        colors, alphas, _ = rasterization(
            means=means,
            quats=quats,
            scales=scales,
            opacities=opacities,
            colors=colors_sh,
            viewmats=viewmat,
            Ks=K_out[None],
            backgrounds=bg,
            render_mode="RGB+ED",
            width=args.width,
            height=args.height,
            packed=False,
            sh_degree=sh_degree,
        )
        rgb = (colors[0, ..., :3].clamp(0.0, 1.0) * 255.0).round().to(torch.uint8).cpu().numpy()
        min_alpha = float(alphas.min().item())
        return rgb, min_alpha

    xs = np.linspace(-max_lat, max_lat, args.grid_nx)
    ys = np.linspace(-max_lat, max_lat, args.grid_ny)
    pick_coords = {
        (0, 0), (args.grid_nx // 2, 0), (args.grid_nx - 1, 0),
        (0, args.grid_ny // 2), (args.grid_nx // 2, args.grid_ny // 2), (args.grid_nx - 1, args.grid_ny // 2),
        (0, args.grid_ny - 1), (args.grid_nx // 2, args.grid_ny - 1), (args.grid_nx - 1, args.grid_ny - 1),
    }

    min_alpha_all = 1.0
    sample_cells: dict[tuple[int, int], np.ndarray] = {}
    idx = 0
    with ThreadPoolExecutor(max_workers=16) as pool:
        futs = []
        for iy, y in enumerate(ys):
            for ix, x in enumerate(xs):
                rgb, ma = render_at(float(x), float(y))
                min_alpha_all = min(min_alpha_all, ma)
                futs.append(pool.submit(Image.fromarray(rgb).save, grid_dir / f"{idx:04d}.png", compress_level=1))
                if (ix, iy) in pick_coords:
                    sample_cells[(ix, iy)] = rgb
                idx += 1
        for fut in futs:
            fut.result()

    thumb_w = args.width // 3
    thumb_h = args.height // 3
    sheet = Image.new("RGB", (thumb_w * 3, thumb_h * 3))
    for ry, iy in enumerate([0, args.grid_ny // 2, args.grid_ny - 1]):
        for rx, ix in enumerate([0, args.grid_nx // 2, args.grid_nx - 1]):
            tile = Image.fromarray(sample_cells[(ix, iy)]).resize((thumb_w, thumb_h), Image.Resampling.LANCZOS)
            sheet.paste(tile, (rx * thumb_w, ry * thumb_h))
    sheet.save(args.out_dir / "contact_sheet_3x3.png")

    with ThreadPoolExecutor(max_workers=8) as pool:
        pfuts = []
        for k, theta in enumerate(np.linspace(0.0, 2.0 * np.pi, args.preview_steps, endpoint=False)):
            rgb, _ = render_at(float(max_lat * np.sin(theta)), float(max_lat * np.cos(theta)))
            pfuts.append(pool.submit(Image.fromarray(rgb).save, prev_dir / f"{k:04d}.png", compress_level=1))
        for fut in pfuts:
            fut.result()

    meta = {
        "type": "static_grid",
        "model": "DA3NESTED-GIANT-LARGE-1.1",
        "orientation": "portrait" if args.height > args.width else "landscape",
        "width": args.width,
        "height": args.height,
        "grid_nx": args.grid_nx,
        "grid_ny": args.grid_ny,
        "center_idx": (args.grid_ny // 2) * args.grid_nx + (args.grid_nx // 2),
        "max_tilt_deg": args.max_tilt_deg,
        "fps": 30,
        "source_resolution": [int(w_src), int(h_src)],
        "equiv35_mm": round(eq35_mm, 2),
        "crop_center_norm": [args.crop_cx, args.crop_cy],
        "zoom": args.zoom,
        "max_disparity": args.max_disparity,
        "min_alpha": round(min_alpha_all, 4),
    }
    (args.out_dir / "meta.json").write_text(json.dumps(meta, indent=2), encoding="utf-8")
    print(f"Done DA3: {idx} grid frames, min_alpha={min_alpha_all:.4f}")


if __name__ == "__main__":
    main()
