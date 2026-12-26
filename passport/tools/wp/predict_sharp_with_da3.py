"""Run ml-sharp 3DGS prediction using DA3 focal length (and optional DA3 depth alignment)."""

from __future__ import annotations

import argparse
import json
from pathlib import Path

import numpy as np
import torch
import torch.nn.functional as F
from PIL import Image

from sharp.models import PredictorParams, create_predictor
from sharp.utils import io as sharp_io
from sharp.utils.gaussians import save_ply, unproject_gaussians


def save_depth_vis(depth_2d: np.ndarray, out_path: Path) -> None:
    d = depth_2d.astype(np.float32)
    valid = np.isfinite(d) & (d > 0)
    if not np.any(valid):
        return
    inv = np.zeros_like(d)
    inv[valid] = 1.0 / np.clip(d[valid], 1e-3, None)
    lo, hi = np.percentile(inv[valid], [2, 98])
    norm = np.clip((inv - lo) / max(hi - lo, 1e-6), 0.0, 1.0)
    Image.fromarray((norm * 255.0).round().astype(np.uint8), mode="L").save(out_path)


@torch.no_grad()
def predict_with_priors(
    predictor,
    image_np: np.ndarray,
    f_px: float,
    da3_depth_np: np.ndarray | None,
    device: torch.device,
    diag_dir: Path | None = None,
):
    internal_shape = (1536, 1536)
    image_pt = torch.from_numpy(image_np.copy()).float().to(device).permute(2, 0, 1) / 255.0
    _, height, width = image_pt.shape
    disparity_factor = torch.tensor([f_px / width], dtype=torch.float32, device=device)

    image_resized_pt = F.interpolate(
        image_pt[None],
        size=(internal_shape[1], internal_shape[0]),
        mode="bilinear",
        align_corners=True,
    )

    depth_gt_pt = None
    if da3_depth_np is not None:
        d_pt = torch.from_numpy(da3_depth_np.copy()).float().to(device)[None, None]
        depth_gt_pt = F.interpolate(
            d_pt,
            size=(internal_shape[1], internal_shape[0]),
            mode="bilinear",
            align_corners=False,
        )

    # Diagnostic inspection of SHARP monodepth before and after depth_alignment
    if diag_dir is not None:
        diag_dir.mkdir(parents=True, exist_ok=True)
        mono_out = predictor.monodepth_model(image_resized_pt)
        mono_raw = disparity_factor[:, None, None, None] / mono_out.disparity.clamp(min=1e-4, max=1e4)
        save_depth_vis(mono_raw[0, 0].detach().cpu().numpy(), diag_dir / "sharp_monodepth_raw.png")
        print(
            f"  [diag] sharp monodepth raw (layer0) min/med/max = "
            f"{mono_raw[0,0].min().item():.3f} / {mono_raw[0,0].median().item():.3f} / {mono_raw[0,0].max().item():.3f}"
        )
        if depth_gt_pt is not None:
            aligned, align_map = predictor.depth_alignment(
                mono_raw, depth_gt_pt, mono_out.decoder_features
            )
            save_depth_vis(aligned[0, 0].detach().cpu().numpy(), diag_dir / "sharp_monodepth_aligned.png")
            print(
                f"  [diag] alignment_map min/mean/max = "
                f"{align_map.min().item():.3f} / {align_map.mean().item():.3f} / {align_map.max().item():.3f}; "
                f"aligned med={aligned[0,0].median().item():.3f}"
            )

    gaussians_ndc = predictor(image_resized_pt, disparity_factor, depth=depth_gt_pt)

    intrinsics = torch.tensor(
        [
            [f_px, 0.0, width / 2.0, 0.0],
            [0.0, f_px, height / 2.0, 0.0],
            [0.0, 0.0, 1.0, 0.0],
            [0.0, 0.0, 0.0, 1.0],
        ],
        dtype=torch.float32,
        device=device,
    )
    intrinsics_resized = intrinsics.clone()
    intrinsics_resized[0] *= internal_shape[0] / width
    intrinsics_resized[1] *= internal_shape[1] / height

    gaussians = unproject_gaussians(
        gaussians_ndc, torch.eye(4, device=device), intrinsics_resized, internal_shape
    )
    return gaussians


def main() -> None:
    parser = argparse.ArgumentParser(description="Run ml-sharp with DA3 priors")
    parser.add_argument("--priors-dir", type=Path, required=True)
    parser.add_argument("--checkpoint", type=Path, required=True)
    parser.add_argument("--out-dir", type=Path, required=True)
    parser.add_argument("--items", type=str, nargs="+", required=True)
    args = parser.parse_args()

    device = torch.device("cuda")
    state_dict = torch.load(args.checkpoint, map_location="cpu", weights_only=True)
    predictor = create_predictor(PredictorParams())
    predictor.load_state_dict(state_dict)
    predictor.eval()
    predictor.to(device)

    args.out_dir.mkdir(parents=True, exist_ok=True)

    for stem in args.items:
        pdir = args.priors_dir / stem
        meta = json.loads((pdir / "da3_meta.json").read_text(encoding="utf-8"))
        da3_depth = np.load(pdir / "da3_depth.npy")
        img_path = Path(meta["image"])
        image, _, f_px_default = sharp_io.load_rgb(img_path)
        height, width = image.shape[:2]
        f_px_da3 = float(meta["f_px_orig"])

        print(
            f"\n=== {stem} ({width}x{height}): SHARP default f_px={f_px_default:.1f} (30mm) "
            f"vs DA3 f_px={f_px_da3:.1f} ({meta['equiv35_sharp_mm']}mm) ==="
        )

        # Variant 1: DA3 focal length only
        gs_focal = predict_with_priors(
            predictor, image, f_px_da3, da3_depth_np=None, device=device, diag_dir=args.out_dir / stem / "diag"
        )
        save_ply(gs_focal, f_px_da3, (height, width), args.out_dir / f"{stem}_da3_focal.ply")

        # Variant 2: DA3 focal length + DA3 depth alignment
        gs_aligned = predict_with_priors(
            predictor, image, f_px_da3, da3_depth_np=da3_depth, device=device, diag_dir=args.out_dir / stem / "diag"
        )
        save_ply(gs_aligned, f_px_da3, (height, width), args.out_dir / f"{stem}_da3_aligned.ply")

        print(f"Saved {stem}_da3_focal.ply and {stem}_da3_aligned.ply")


if __name__ == "__main__":
    main()
