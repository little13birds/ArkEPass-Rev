"""Interactive local 3D parallax wallpaper viewer for 9x9 view grids / All-I MP4s."""

from __future__ import annotations

import argparse
import json
import math
import tkinter as tk
from collections import OrderedDict
from dataclasses import dataclass
from pathlib import Path

import cv2
import numpy as np
from PIL import Image, ImageTk


class VideoFrames:
    """Seek independently decodable frames, retaining only a small RAM cache."""
    def __init__(self, path: Path, count: int):
        self.cap = cv2.VideoCapture(str(path), cv2.CAP_FFMPEG)
        self.count = count
        self.cache = OrderedDict()
        self.next_index = 0
        if not self.cap.isOpened() or int(self.cap.get(cv2.CAP_PROP_FRAME_COUNT)) < count:
            self.cap.release()
            raise ValueError(f"Invalid grid video: {path}")

    def __len__(self):
        return self.count

    def __getitem__(self, index: int):
        if not 0 <= index < self.count:
            raise IndexError(index)
        if index in self.cache:
            self.cache.move_to_end(index)
            return self.cache[index]
        if index != self.next_index:
            self.cap.set(cv2.CAP_PROP_POS_FRAMES, index)
        ok, bgr = self.cap.read()
        if not ok:
            raise RuntimeError(f"Cannot decode view {index}")
        self.next_index = index+1
        rgb = cv2.cvtColor(bgr, cv2.COLOR_BGR2RGB)
        self.cache[index] = rgb
        if len(self.cache) > 16:
            self.cache.popitem(last=False)
        return rgb

    def close(self):
        self.cap.release()
        self.cache.clear()


@dataclass
class WallpaperScene:
    name: str
    meta: dict
    frames: list[np.ndarray] | VideoFrames  # RGB uint8 HWC indexed by row and column


def load_scene(scene_dir: Path) -> WallpaperScene | None:
    meta_path = scene_dir / "meta.json"
    if not meta_path.is_file():
        return None
    meta = json.loads(meta_path.read_text(encoding="utf-8"))
    nx = int(meta.get("grid_nx", 9))
    ny = int(meta.get("grid_ny", 9))
    expected = nx * ny

    frames: list[np.ndarray] = []
    grid_dir = scene_dir / "grid_frames"
    mp4_candidates = list(scene_dir.glob("*_grid.mp4")) + list(scene_dir.glob("*.mp4"))
    mp4_candidates = [p for p in mp4_candidates if "preview" not in p.name.lower()]

    if mp4_candidates:
        try:
            video = VideoFrames(mp4_candidates[0], expected)
            return WallpaperScene(name=scene_dir.name, meta=meta, frames=video)
        except ValueError:
            pass

    if len(frames) < expected and grid_dir.is_dir() and len(list(grid_dir.glob("*.png"))) >= expected:
        frames.clear()
        for idx in range(expected):
            img_path = grid_dir / f"{idx:04d}.png"
            if not img_path.is_file():
                return None
            frames.append(np.asarray(Image.open(img_path).convert("RGB")))

    if len(frames) < expected:
        return None
    return WallpaperScene(name=scene_dir.name, meta=meta, frames=frames[:expected])


def discover_scenes(root: Path) -> list[WallpaperScene]:
    scenes: list[WallpaperScene] = []
    if (root / "meta.json").is_file():
        sc = load_scene(root)
        if sc:
            scenes.append(sc)
        return scenes
    if root.is_dir():
        for sub in sorted(root.iterdir()):
            if sub.is_dir():
                sc = load_scene(sub)
                if sc:
                    scenes.append(sc)
    return scenes


class ViewerApp:
    def __init__(self, root_tk: tk.Tk, scenes: list[WallpaperScene]) -> None:
        self.root = root_tk
        self.root.title("3D Parallax Wallpaper Viewer")
        self.root.configure(bg="#111317")

        self.scenes = scenes
        self.scene_idx = 0

        self.gx = 0.0  # [-1, +1] normalized X view coordinate
        self.gy = 0.0  # [-1, +1] normalized Y view coordinate
        self.auto_orbit = False
        self.orbit_phase = 0.0
        self.blend_mode = False  # False = exact discrete board frame; True = bilinear preview
        self.show_hud = True
        self.pressed_keys: set[str] = set()
        self.tk_img: ImageTk.PhotoImage | None = None

        self.canvas_label = tk.Label(self.root, bg="#111317", bd=0)
        self.canvas_label.pack(padx=12, pady=(12, 6))

        self.status_var = tk.StringVar()
        self.status_label = tk.Label(
            self.root,
            textvariable=self.status_var,
            bg="#1b1f26",
            fg="#e5e9f0",
            font=("Consolas", 10),
            padx=12,
            pady=6,
            justify="left",
        )
        self.status_label.pack(fill="x", padx=12, pady=(0, 12))

        self.root.bind("<KeyPress>", self._on_key_press)
        self.root.bind("<KeyRelease>", self._on_key_release)
        self.root.bind("<FocusOut>", lambda _e: self.pressed_keys.clear())

        self.root.protocol("WM_DELETE_WINDOW", self._close)
        self._reset_view()
        self._tick()

    @property
    def scene(self) -> WallpaperScene:
        return self.scenes[self.scene_idx]

    def _close(self) -> None:
        for scene in self.scenes:
            if isinstance(scene.frames, VideoFrames):
                scene.frames.close()
        self.root.destroy()

    def _reset_view(self) -> None:
        self.gx = 0.0
        self.gy = 0.0
        self.orbit_phase = 0.0
        self._render_current()

    def _switch_scene(self, idx: int) -> None:
        if 0 <= idx < len(self.scenes):
            self.scene_idx = idx
            self._reset_view()

    def _on_key_press(self, event: tk.Event) -> None:
        k = event.keysym.lower()
        if k == "escape":
            self._close()
            return
        if k == "space":
            self.auto_orbit = not self.auto_orbit
            return
        if k == "r":
            self.auto_orbit = False
            self._reset_view()
            return
        if k == "b":
            self.blend_mode = not self.blend_mode
            self._render_current()
            return
        if k == "h":
            self.show_hud = not self.show_hud
            if self.show_hud:
                self.status_label.pack(fill="x", padx=12, pady=(0, 12))
            else:
                self.status_label.pack_forget()
            return
        if k == "tab" or k == "n":
            self._switch_scene((self.scene_idx + 1) % len(self.scenes))
            return
        if k.isdigit():
            n = int(k)
            if 1 <= n <= len(self.scenes):
                self._switch_scene(n - 1)
                return
        if k in ("left", "right", "up", "down", "a", "d", "w", "s"):
            self.auto_orbit = False
            self.pressed_keys.add(k)

    def _on_key_release(self, event: tk.Event) -> None:
        self.pressed_keys.discard(event.keysym.lower())

    def _get_frame_rgb(self) -> tuple[np.ndarray, int, int, int]:
        sc = self.scene
        nx = int(sc.meta.get("grid_nx", 9))
        ny = int(sc.meta.get("grid_ny", 9))

        fx = (self.gx + 1.0) * 0.5 * (nx - 1)
        fy = (self.gy + 1.0) * 0.5 * (ny - 1)
        fx = float(np.clip(fx, 0.0, nx - 1.0))
        fy = float(np.clip(fy, 0.0, ny - 1.0))

        ix = int(round(fx))
        iy = int(round(fy))
        idx = iy * nx + ix

        if not self.blend_mode:
            return sc.frames[idx], ix, iy, idx

        x0 = min(int(math.floor(fx)), nx - 1)
        y0 = min(int(math.floor(fy)), ny - 1)
        x1 = min(x0 + 1, nx - 1)
        y1 = min(y0 + 1, ny - 1)
        tx = fx - x0
        ty = fy - y0

        f00 = sc.frames[y0 * nx + x0].astype(np.float32)
        f10 = sc.frames[y0 * nx + x1].astype(np.float32)
        f01 = sc.frames[y1 * nx + x0].astype(np.float32)
        f11 = sc.frames[y1 * nx + x1].astype(np.float32)
        top = f00 * (1.0 - tx) + f10 * tx
        bot = f01 * (1.0 - tx) + f11 * tx
        blended = np.clip(top * (1.0 - ty) + bot * ty, 0, 255).astype(np.uint8)
        return blended, ix, iy, idx

    def _fit_size(self, w: int, h: int) -> tuple[int, int]:
        scr_w = self.root.winfo_screenwidth() - 80
        scr_h = self.root.winfo_screenheight() - 160
        scale = min(1.0, scr_w / float(w), scr_h / float(h))
        return max(1, int(round(w * scale))), max(1, int(round(h * scale)))

    def _render_current(self) -> None:
        rgb, ix, iy, idx = self._get_frame_rgb()
        h, w = rgb.shape[:2]
        disp_w, disp_h = self._fit_size(w, h)
        pil_img = Image.fromarray(rgb)
        if (disp_w, disp_h) != (w, h):
            pil_img = pil_img.resize((disp_w, disp_h), Image.Resampling.BILINEAR)
        self.tk_img = ImageTk.PhotoImage(pil_img)
        self.canvas_label.configure(image=self.tk_img)

        sc = self.scene
        nx = int(sc.meta.get("grid_nx", 9))
        ny = int(sc.meta.get("grid_ny", 9))
        max_deg = float(sc.meta.get("max_tilt_deg", 25.0))
        yaw_deg = self.gx * max_deg
        pitch_deg = self.gy * max_deg
        mode_str = "AUTO-ORBIT" if self.auto_orbit else "MANUAL"
        interp_str = "BLEND" if self.blend_mode else "DISCRETE(Board)"
        self.status_var.set(
            f"[{self.scene_idx + 1}/{len(self.scenes)}] {sc.name} ({w}x{h}) | "
            f"Grid ({ix},{iy})/{nx}x{ny} frame={idx:02d} | Tilt X:{yaw_deg:+5.1f}deg Y:{pitch_deg:+5.1f}deg | "
            f"{mode_str} | {interp_str}\n"
            f"Keys: Arrow/WASD=Tilt  Space=Auto-Traverse  B=Blend/Discrete  R=Center  Tab/1-9=Switch Scene  Esc=Quit"
        )

    def _tick(self) -> None:
        dt = 0.025  # ~40 Hz UI update
        changed = False

        if self.auto_orbit:
            self.orbit_phase += dt * 1.45
            # Smooth spiral/Lissajous traversal covering rim and center depth cues
            r = 0.72 + 0.28 * math.sin(self.orbit_phase * 0.5)
            self.gx = float(np.clip(r * math.cos(self.orbit_phase), -1.0, 1.0))
            self.gy = float(np.clip(r * math.sin(self.orbit_phase), -1.0, 1.0))
            changed = True
        elif self.pressed_keys:
            step = 0.065
            dx = 0.0
            dy = 0.0
            if "left" in self.pressed_keys or "a" in self.pressed_keys:
                dx -= step
            if "right" in self.pressed_keys or "d" in self.pressed_keys:
                dx += step
            if "up" in self.pressed_keys or "w" in self.pressed_keys:
                dy -= step
            if "down" in self.pressed_keys or "s" in self.pressed_keys:
                dy += step
            if dx != 0.0 or dy != 0.0:
                self.gx = float(np.clip(self.gx + dx, -1.0, 1.0))
                self.gy = float(np.clip(self.gy + dy, -1.0, 1.0))
                changed = True

        if changed:
            self._render_current()

        self.root.after(25, self._tick)


def main() -> None:
    parser = argparse.ArgumentParser(description="Interactive 3D parallax wallpaper viewer")
    parser.add_argument(
        "path",
        nargs="?",
        default=r"<repo>/wp\out",
        help="Path to wp/out directory or a single scene directory",
    )
    args = parser.parse_args()

    scenes = discover_scenes(Path(args.path))
    if not scenes:
        raise SystemExit(f"No valid scenes (meta.json + frames/mp4) found under: {args.path}")

    root = tk.Tk()
    ViewerApp(root, scenes)
    root.mainloop()


if __name__ == "__main__":
    main()

