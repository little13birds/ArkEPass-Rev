"""Export depth maps and camera intrinsics from Depth-Anything-3 for ml-sharp."""

from __future__ import annotations

import argparse
import json
import math
from pathlib import Path

import numpy as np
import torch
from PIL import Image

from depth_anything_3.api import DepthAnything3


def main() -> None:
    parser = argparse.ArgumentParser(description="Export DA3 depth & intrinsics priors")
    parser.add_argument("--images", type=Path, nargs="+", required=True)
    parser.add_argument("--model-dir", type=Path, required=True)
    parser.add_argument("--out-dir", type=Path, required=True)
    parser.add_argument("--process-res", type=int, default=896)
    args = parser.parse_args()

    device = torch.device("cuda")
    model = DepthAnything3.from_pretrained(str(args.model_dir)).to(device)
    model.eval()

    args.out_dir.mkdir(parents=True, exist_ok=True)
    diag_d = math.hypot(36.0, 24.0)

    for img_path in args.images:
        with Image.open(img_path) as im:
            orig_w, orig_h = im.size

        pred = model.inference(
            [str(img_path)],
            process_res=args.process_res,
            process_res_method="upper_bound_resize",
            infer_gs=False,
        )
        depth = np.asarray(pred.depth[0], dtype=np.float32)  # (H_da3, W_da3)
        intr = np.asarray(pred.intrinsics[0], dtype=np.float32)  # (3, 3)
        h_da3, w_da3 = depth.shape

        fx_da3 = float(intr[0, 0])
        fy_da3 = float(intr[1, 1])
        fx_orig = fx_da3 * (orig_w / float(w_da3))
        fy_orig = fy_da3 * (orig_h / float(h_da3))
        f_px_orig = math.sqrt(fx_orig * fy_orig)
        eq35_sharp = f_px_orig * diag_d / math.hypot(orig_w, orig_h)

        item_dir = args.out_dir / img_path.stem
        item_dir.mkdir(parents=True, exist_ok=True)
        np.save(item_dir / "da3_depth.npy", depth)
        np.save(item_dir / "da3_intrinsics.npy", intr)

        meta = {
            "image": str(img_path),
            "orig_wh": [orig_w, orig_h],
            "da3_wh": [int(w_da3), int(h_da3)],
            "fx_da3": fx_da3,
            "fy_da3": fy_da3,
            "fx_orig": fx_orig,
            "fy_orig": fy_orig,
            "f_px_orig": f_px_orig,
            "equiv35_sharp_mm": round(eq35_sharp, 2),
            "is_metric": bool(getattr(pred, "is_metric", False)),
            "scale_factor": float(pred.scale_factor) if getattr(pred, "scale_factor", None) is not None else None,
            "depth_min": float(np.nanmin(depth)),
            "depth_median": float(np.nanmedian(depth)),
            "depth_max": float(np.nanmax(depth)),
        }
        (item_dir / "da3_meta.json").write_text(json.dumps(meta, indent=2), encoding="utf-8")
        print(
            f"{img_path.name}: orig={orig_w}x{orig_h}, da3={w_da3}x{h_da3}, "
            f"fx_orig={fx_orig:.1f}, fy_orig={fy_orig:.1f}, f_px={f_px_orig:.1f} (eq35={eq35_sharp:.2f}mm), "
            f"depth=[{meta['depth_min']:.3f}, {meta['depth_median']:.3f}, {meta['depth_max']:.3f}], "
            f"metric={meta['is_metric']}, scale_factor={meta['scale_factor']}"
        )


if __name__ == "__main__":
    main()
