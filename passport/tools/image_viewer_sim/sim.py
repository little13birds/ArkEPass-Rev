"""Interactive 360x640 host simulator for image_viewer-v2.

Maps mouse motion through a synthetic LSM6DS3TR-C (accel + gyro) sensor shim
into the REAL compiled C library (`iv_sim_core.dll`: attitude.c +
epass_imu_cursor.c + iv_view.c + iv_gesture.c).

Controls:
  Mouse Move           Tilt simulated handheld board (feeds accel + gyro)
  Left / Key 1         KEY1 (Prev in view; diagonal Zoom quadrants in cursor)
  Right / Key 2        KEY2 (Next in view; cardinal Quick quadrants in cursor)
  Middle / Key 3       KEY3 (Enter cursor mode; press & drag to Pan)
  Key 4 / Esc          KEY4 (Exit cursor mode)
  R                    Recenter pose + Fit image
  N                    Toggle simulated IMU sensor noise
  O                    Open another image
"""

from __future__ import annotations

import argparse
import ctypes
import math
import os
import random
import sys
import tkinter as tk
from pathlib import Path
from tkinter import filedialog

from PIL import Image, ImageOps, ImageTk

SCREEN_W = 360
SCREEN_H = 640
GRAVITY = 9.80665
DEFAULT_IMAGE = r"<local-user-path>"
IMAGE_EXTS = {".jpg", ".jpeg", ".png", ".bmp", ".gif"}
TICK_MS = 16


class SimState(ctypes.Structure):
    _fields_ = [
        ("mode", ctypes.c_int),
        ("cursor_visible", ctypes.c_int),
        ("cursor_state", ctypes.c_int),
        ("cursor_x", ctypes.c_int),
        ("cursor_y", ctypes.c_int),
        ("cursor_color", ctypes.c_uint32),
        ("cursor_arm", ctypes.c_int),
        ("cursor_dot", ctypes.c_int),
        ("drag_kind", ctypes.c_int),
        ("anchor_x", ctypes.c_int),
        ("anchor_y", ctypes.c_int),
        ("show_box", ctypes.c_int),
        ("hint_action", ctypes.c_int),
        ("img_x", ctypes.c_int),
        ("img_y", ctypes.c_int),
        ("img_w", ctypes.c_int),
        ("img_h", ctypes.c_int),
        ("rot_deg", ctypes.c_int),
        ("zoom", ctypes.c_float),
        ("abs_scale", ctypes.c_float),
        ("tilt_x_deg", ctypes.c_float),
        ("tilt_y_deg", ctypes.c_float),
        ("gyro_dps", ctypes.c_float),
    ]


class CoreBridge:
    def __init__(self, dll_path: Path) -> None:
        self.lib = ctypes.CDLL(str(dll_path))
        self.lib.sim_init.argtypes = [ctypes.c_int, ctypes.c_int]
        self.lib.sim_set_image.argtypes = [ctypes.c_int, ctypes.c_int]
        self.lib.sim_reset_pose.argtypes = []
        self.lib.sim_step_imu.argtypes = [
            ctypes.c_float, ctypes.c_float, ctypes.c_float,
            ctypes.c_float, ctypes.c_float, ctypes.c_float,
            ctypes.c_float, ctypes.c_uint32,
        ]
        self.lib.sim_key_event.argtypes = [ctypes.c_int, ctypes.c_int, ctypes.c_uint32]
        self.lib.sim_key_event.restype = ctypes.c_int
        self.lib.sim_get_state.argtypes = [ctypes.POINTER(SimState)]
        self.lib.sim_action_label.argtypes = [ctypes.c_int, ctypes.c_int]
        self.lib.sim_action_label.restype = ctypes.c_char_p

    def state(self) -> SimState:
        st = SimState()
        self.lib.sim_get_state(ctypes.byref(st))
        return st

    def action_label(self, action: int, zh: bool = True) -> str:
        raw = self.lib.sim_action_label(action, 1 if zh else 0)
        return raw.decode("utf-8", errors="replace") if raw else ""


class MouseToImuShim:
    """Converts 2D mouse coordinates into realistic 6-axis board accel + gyro."""

    def __init__(self, max_tilt_deg: float = 20.0) -> None:
        self.max_tilt_deg = max_tilt_deg
        self.target_rx = 0.0  # tilt around board X (cursor Y axis)
        self.target_ry = 0.0  # tilt around board Y (cursor X axis)
        self.cur_rx = 0.0
        self.cur_ry = 0.0
        self.noise_enabled = False
        self.last_accel = (0.0, 0.0, GRAVITY)
        self.last_gyro = (0.0, 0.0, 0.0)

    def set_mouse(self, mx: float, my: float) -> None:
        nx = max(-1.0, min(1.0, (mx / (SCREEN_W - 1)) * 2.0 - 1.0))
        ny = max(-1.0, min(1.0, (my / (SCREEN_H - 1)) * 2.0 - 1.0))
        # Match attitude_update (dq = q * (0, gx, gy, gz)) + attitude_tilt
        # + epass_imu_cursor_update(tilt.y, -tilt.x, ...):
        #   +rx (+gx) -> up.y > 0 -> tilt.y > 0  -> cursor RIGHT (+X)
        #   +ry (+gy) -> up.x < 0 -> -tilt.x > 0 -> cursor DOWN  (+Y)
        self.target_rx = math.radians(nx * self.max_tilt_deg)
        self.target_ry = math.radians(ny * self.max_tilt_deg)

    def reset(self) -> None:
        self.target_rx = self.target_ry = 0.0
        self.cur_rx = self.cur_ry = 0.0

    def step(self, dt: float) -> tuple[float, float, float, float, float, float]:
        # Smooth handheld wrist dynamics.
        alpha = 1.0 - math.exp(-18.0 * dt)
        new_rx = self.cur_rx + (self.target_rx - self.cur_rx) * alpha
        new_ry = self.cur_ry + (self.target_ry - self.cur_ry) * alpha
        drx = (new_rx - self.cur_rx) / dt
        dry = (new_ry - self.cur_ry) / dt
        self.cur_rx = new_rx
        self.cur_ry = new_ry

        # Body-frame gyro matching attitude_update(dq = q * (0, gx, gy, gz))
        # where up = R^T * (0,0,1) -> tilt.x = atan2(up.x, ...), tilt.y = atan2(up.y, ...).
        # Rotating around -Y shifts up.x positive; rotating around +X shifts up.y positive.
        gx = drx
        gy = dry
        gz = 0.0

        # Gravity vector projected into board frame.
        ax = -math.sin(self.cur_ry) * GRAVITY
        ay = math.sin(self.cur_rx) * GRAVITY
        az = math.cos(self.cur_rx) * math.cos(self.cur_ry) * GRAVITY

        if self.noise_enabled:
            ax += random.gauss(0.0, 0.06)
            ay += random.gauss(0.0, 0.06)
            az += random.gauss(0.0, 0.06)
            gx += random.gauss(0.0, 0.008)
            gy += random.gauss(0.0, 0.008)
            gz += random.gauss(0.0, 0.006)

        self.last_accel = (ax, ay, az)
        self.last_gyro = (gx, gy, gz)
        return ax, ay, az, gx, gy, gz


def run_self_test(bridge: CoreBridge, image_path: Path) -> int:
    img = ImageOps.exif_transpose(Image.open(image_path))
    w, h = img.size
    bridge.lib.sim_init(SCREEN_W, SCREEN_H)
    bridge.lib.sim_set_image(w, h)
    shim = MouseToImuShim(max_tilt_deg=20.0)
    t_ms = 0
    dt = TICK_MS / 1000.0

    # Enter cursor mode with KEY3.
    rc = bridge.lib.sim_key_event(3, 1, t_ms)
    assert rc == 100, f"expected enter cursor (100), got {rc}"

    # Move mouse right & down -> verify cursor actually moves RIGHT (>180) and DOWN (>320)!
    shim.set_mouse(320, 560)
    for _ in range(45):
        t_ms += TICK_MS
        bridge.lib.sim_step_imu(*shim.step(dt), dt, t_ms)
    st = bridge.state()
    print(f"SELF-TEST tilt_xy=({st.tilt_x_deg:.2f}, {st.tilt_y_deg:.2f}) cursor=({st.cursor_x}, {st.cursor_y}) state={st.cursor_state}")
    assert st.cursor_x > 210, f"cursor did not move right! x={st.cursor_x}"
    assert st.cursor_y > 360, f"cursor did not move down! y={st.cursor_y}"

    # Test KEY1 box zoom drag (anchor at 120,200 -> drag SE to 240,380).
    shim.set_mouse(120, 200)
    for _ in range(30):
        t_ms += TICK_MS
        bridge.lib.sim_step_imu(*shim.step(dt), dt, t_ms)
    bridge.lib.sim_key_event(1, 1, t_ms)
    st_a = bridge.state()
    shim.set_mouse(260, 420)
    for _ in range(30):
        t_ms += TICK_MS
        bridge.lib.sim_step_imu(*shim.step(dt), dt, t_ms)
    st_b = bridge.state()
    assert st_b.drag_kind == 1 and st_b.show_box == 1, f"expected box zoom preview, got drag={st_b.drag_kind} box={st_b.show_box}"
    assert st_b.anchor_x == st_a.cursor_x and st_b.anchor_y == st_a.cursor_y
    act = bridge.lib.sim_key_event(1, 0, t_ms)
    st_after = bridge.state()
    assert act == 1 and st_after.zoom > 1.2, f"expected BOX_ZOOM (1), got act={act} zoom={st_after.zoom}"

    # Test KEY4 exit cursor mode.
    rc = bridge.lib.sim_key_event(4, 1, t_ms)
    assert rc == 101 and bridge.state().mode == 0
    print(f"SELF-TEST PASS: image={image_path.name} ({w}x{h}) zoom_after_box={st_after.zoom:.2f}x")
    return 0


class SimulatorApp:
    def __init__(self, root: tk.Tk, bridge: CoreBridge, initial_path: Path) -> None:
        self.root = root
        self.bridge = bridge
        self.shim = MouseToImuShim(max_tilt_deg=20.0)
        self.now_ms = 0
        self.keys_down: set[int] = set()
        self.last_event_text = "就绪 — 按 3 或中键进入光标模式"
        self.gallery: list[Path] = []
        self.gallery_idx = 0
        self.orig_img: Image.Image | None = None
        self.rot_cache: dict[int, Image.Image] = {}
        self.tk_img: ImageTk.PhotoImage | None = None
        self.last_render_key: tuple[int, int, int, int] | None = None

        root.title("image_viewer-v2 · Mouse→IMU 模拟器 (360×640)")
        root.configure(bg="#141414")
        root.resizable(False, False)

        main = tk.Frame(root, bg="#141414", padx=12, pady=12)
        main.pack()

        self.canvas = tk.Canvas(
            main, width=SCREEN_W, height=SCREEN_H,
            bg="#000000", highlightthickness=2, highlightbackground="#3e424a",
            cursor="none",
        )
        self.canvas.grid(row=0, column=0, rowspan=2, padx=(0, 14))

        side = tk.Frame(main, bg="#1c1e22", width=270, padx=12, pady=12)
        side.grid(row=0, column=1, sticky="ns")
        side.grid_propagate(False)

        tk.Label(side, text="IMU 光标 + Vivado 手势模拟器", fg="#ffffff", bg="#1c1e22",
                 font=("Microsoft YaHei UI", 11, "bold"), anchor="w").pack(fill="x")
        tk.Label(side, text="直连真实 C 核心: iv_sim_core.dll", fg="#9bc8ff", bg="#1c1e22",
                 font=("Consolas", 9), anchor="w").pack(fill="x", pady=(2, 10))

        self.lbl_mode = tk.Label(side, text="", fg="#ffffff", bg="#26282c",
                                 font=("Microsoft YaHei UI", 10, "bold"), pady=6)
        self.lbl_mode.pack(fill="x", pady=(0, 8))

        self.lbl_telemetry = tk.Label(side, text="", fg="#b6beca", bg="#1c1e22",
                                      font=("Consolas", 9), justify="left", anchor="w")
        self.lbl_telemetry.pack(fill="x", pady=(0, 8))

        self.lbl_event = tk.Label(side, text=self.last_event_text, fg="#f4b942", bg="#26282c",
                                  font=("Microsoft YaHei UI", 9), wraplength=240, justify="left",
                                  anchor="w", padx=8, pady=6)
        self.lbl_event.pack(fill="x", pady=(0, 10))

        # Visual physical key indicators
        btn_row = tk.Frame(side, bg="#1c1e22")
        btn_row.pack(fill="x", pady=(0, 10))
        self.key_badges: dict[int, tk.Label] = {}
        for k, txt in [(1, "1 缩放/左"), (2, "2 快捷/右"), (3, "3 拖动/中"), (4, "4 退出")]:
            b = tk.Label(btn_row, text=txt, fg="#b6beca", bg="#30343a",
                         font=("Microsoft YaHei UI", 8), pady=5)
            b.pack(fill="x", pady=2)
            self.key_badges[k] = b

        legend = (
            "操作说明（鼠标 + 键盘 1/2/3/4 均可）\n"
            "• 鼠标移动 = 倾斜板子 (经由 accel/gyro)\n"
            "• 按 3 / 中键：普通态进入光标；光标态拖动平移\n"
            "• 按 1 / 左键拖动（四象限缩放）：\n"
            "    ↘ 框选放大   ↖ 复原 Fit\n"
            "    ↗ 放大 ×1.5  ↙ 缩小 ÷1.5\n"
            "• 按 2 / 右键拖动（四象限快捷）：\n"
            "    ← 上一张  → 下一张  ↑ 旋转  ↓ 1:1/Fit\n"
            "• 死区内松开 = 空操作（预留扩展）\n"
            "• 按 4 / Esc = 退出光标模式\n"
            "• R = 归中+Fit  |  N = 开关噪声  |  O = 打开"
        )
        tk.Label(side, text=legend, fg="#8c96a6", bg="#1c1e22",
                 font=("Microsoft YaHei UI", 8), justify="left", anchor="w").pack(fill="x")

        self.bridge.lib.sim_init(SCREEN_W, SCREEN_H)
        self.load_image_path(initial_path)

        # Mouse events -> IMU sensor / physical keys
        self.canvas.bind("<Motion>", self.on_mouse_move)
        self.canvas.bind("<ButtonPress-1>", lambda _e: self.send_key(1, True))
        self.canvas.bind("<ButtonRelease-1>", lambda _e: self.send_key(1, False))
        self.canvas.bind("<ButtonPress-2>", lambda _e: self.send_key(3, True))
        self.canvas.bind("<ButtonRelease-2>", lambda _e: self.send_key(3, False))
        self.canvas.bind("<ButtonPress-3>", lambda _e: self.send_key(2, True))
        self.canvas.bind("<ButtonRelease-3>", lambda _e: self.send_key(2, False))

        # Keyboard 1/2/3/4 (press & release) -> physical keys
        root.bind("<KeyPress>", self.on_key_press)
        root.bind("<KeyRelease>", self.on_key_release)

        self.root.after(TICK_MS, self.tick)

    def load_image_path(self, path: Path) -> None:
        if not path.exists():
            self.last_event_text = f"未找到图片: {path}"
            return
        folder = path.parent
        files = sorted(p for p in folder.iterdir() if p.is_file() and p.suffix.lower() in IMAGE_EXTS)
        self.gallery = files if files else [path]
        self.gallery_idx = self.gallery.index(path) if path in self.gallery else 0
        self._open_current()

    def _open_current(self) -> None:
        path = self.gallery[self.gallery_idx]
        img = ImageOps.exif_transpose(Image.open(path)).convert("RGB")
        self.orig_img = img
        self.rot_cache = {0: img}
        self.last_render_key = None
        self.bridge.lib.sim_set_image(img.width, img.height)
        self.last_event_text = f"已打开: {path.name} ({img.width}x{img.height})"

    def _oriented_img(self, rot_deg: int) -> Image.Image:
        rot = rot_deg % 360
        if rot not in self.rot_cache:
            assert self.orig_img is not None
            # PIL rotate is CCW, so clockwise = -rot.
            self.rot_cache[rot] = self.orig_img.rotate(-rot, expand=True)
        return self.rot_cache[rot]

    def on_mouse_move(self, event: tk.Event) -> None:
        self.shim.set_mouse(event.x, event.y)

    def on_key_press(self, event: tk.Event) -> None:
        sym = event.keysym.lower()
        if sym in ("1", "2", "3", "4"):
            k = int(sym)
            if k not in self.keys_down:
                self.send_key(k, True)
        elif sym == "escape":
            self.send_key(4, True)
        elif sym == "r":
            self.shim.reset()
            self.bridge.lib.sim_reset_pose()
            self.bridge.lib.sim_set_image(*self.orig_img.size) if self.orig_img else None
            self.last_render_key = None
            self.last_event_text = "已归中姿态并复原 Fit"
        elif sym == "n":
            self.shim.noise_enabled = not self.shim.noise_enabled
            self.last_event_text = f"传感器噪声模拟: {'开启' if self.shim.noise_enabled else '关闭'}"
        elif sym == "o":
            chosen = filedialog.askopenfilename(
                title="选择测试图片",
                filetypes=[("Images", "*.jpg *.jpeg *.png *.bmp *.gif"), ("All", "*.*")],
            )
            if chosen:
                self.load_image_path(Path(chosen))

    def on_key_release(self, event: tk.Event) -> None:
        sym = event.keysym.lower()
        if sym in ("1", "2", "3", "4"):
            self.send_key(int(sym), False)
        elif sym == "escape":
            self.send_key(4, False)

    def send_key(self, key: int, pressed: bool) -> None:
        if pressed:
            self.keys_down.add(key)
        else:
            self.keys_down.discard(key)
        rc = self.bridge.lib.sim_key_event(key, 1 if pressed else 0, self.now_ms)
        if rc == 100:
            self.last_event_text = "进入光标模式 (KEY3)"
        elif rc == 101:
            self.last_event_text = "退出光标模式 (KEY4)"
        elif rc == 102:
            self.last_event_text = "普通态按 KEY4 → 将返回目录列表"
        elif rc == 5 and len(self.gallery) > 1:  # IV_ACT_PREV_IMG
            self.gallery_idx = (self.gallery_idx - 1) % len(self.gallery)
            self._open_current()
        elif rc == 6 and len(self.gallery) > 1:  # IV_ACT_NEXT_IMG
            self.gallery_idx = (self.gallery_idx + 1) % len(self.gallery)
            self._open_current()
        elif rc > 0:
            self.last_event_text = f"执行: {self.bridge.action_label(rc, True)}"
        elif not pressed and key in (1, 2):
            self.last_event_text = "死区松开 → 空操作 (预留)"

    def tick(self) -> None:
        self.now_ms += TICK_MS
        dt = TICK_MS / 1000.0
        sensor = self.shim.step(dt)
        self.bridge.lib.sim_step_imu(*sensor, dt, self.now_ms)
        st = self.bridge.state()
        self.render(st)
        self.root.after(TICK_MS, self.tick)

    def render(self, st: SimState) -> None:
        c = self.canvas
        c.delete("overlay")

        if self.orig_img is not None and st.img_w > 0 and st.img_h > 0:
            key = (st.rot_deg, st.img_w, st.img_h, self.gallery_idx)
            if key != self.last_render_key:
                self.last_render_key = key
                base = self._oriented_img(st.rot_deg)
                # Fast crop-or-resize to keep 60fps smooth on huge phone photos.
                if st.img_w <= 2400 and st.img_h <= 2400:
                    disp = base.resize((st.img_w, st.img_h), Image.Resampling.BILINEAR)
                    self.tk_img = ImageTk.PhotoImage(disp)
                    self._use_crop = False
                else:
                    self._use_crop = True
            if getattr(self, "_use_crop", False):
                base = self._oriented_img(st.rot_deg)
                scale_x = base.width / st.img_w
                scale_y = base.height / st.img_h
                sx0 = max(0.0, -st.img_x * scale_x)
                sy0 = max(0.0, -st.img_y * scale_y)
                sx1 = min(float(base.width), (SCREEN_W - st.img_x) * scale_x)
                sy1 = min(float(base.height), (SCREEN_H - st.img_y) * scale_y)
                dx0 = max(0, st.img_x)
                dy0 = max(0, st.img_y)
                dw = max(1, min(SCREEN_W, st.img_x + st.img_w) - dx0)
                dh = max(1, min(SCREEN_H, st.img_y + st.img_h) - dy0)
                crop = base.crop((int(sx0), int(sy0), max(int(sx0) + 1, int(sx1)), max(int(sy0) + 1, int(sy1))))
                disp = crop.resize((dw, dh), Image.Resampling.BILINEAR)
                self.tk_img = ImageTk.PhotoImage(disp)
                c.delete("photo")
                c.create_image(dx0, dy0, anchor="nw", image=self.tk_img, tags="photo")
            else:
                c.delete("photo")
                c.create_image(st.img_x, st.img_y, anchor="nw", image=self.tk_img, tags="photo")

        # Fixed anchor coordinate lines during drag
        if st.mode == 1 and st.drag_kind != 0:
            ax, ay = st.anchor_x, st.anchor_y
            c.create_line(0, ay, SCREEN_W, ay, fill="#f4b942", dash=(4, 4), tags="overlay")
            c.create_line(ax, 0, ax, SCREEN_H, fill="#f4b942", dash=(4, 4), tags="overlay")
            c.create_oval(ax - 4, ay - 4, ax + 4, ay + 4, fill="#f4b942", outline="#000000", tags="overlay")

            if st.show_box:
                x0, y0 = min(ax, st.cursor_x), min(ay, st.cursor_y)
                x1, y1 = max(ax, st.cursor_x), max(ay, st.cursor_y)
                c.create_rectangle(x0, y0, x1, y1, outline="#9bc8ff", width=2,
                                   fill="#9bc8ff", stipple="gray25", tags="overlay")

            hint = self.bridge.action_label(st.hint_action, True)
            hx = st.cursor_x + 12
            hy = st.cursor_y - 26
            if hx + 96 > SCREEN_W:
                hx = st.cursor_x - 104
            if hy < 4:
                hy = st.cursor_y + 12
            c.create_rectangle(hx, hy, hx + 92, hy + 20, fill="#101010", outline="#3e424a", tags="overlay")
            c.create_text(hx + 46, hy + 10, text=hint, fill="#ffffff",
                          font=("Microsoft YaHei UI", 8), tags="overlay")

        # Exact 17x17 crosshair cursor driven by C core
        if st.mode == 1 and st.cursor_visible:
            cx, cy = st.cursor_x, st.cursor_y
            col = f"#{st.cursor_color:06x}"
            gap = 2
            arm = st.cursor_arm
            for s0, e0 in [(cx - gap - arm, cx - gap), (cx + gap, cx + gap + arm)]:
                c.create_line(s0, cy - 1, e0 + 1, cy - 1, fill="#000000", tags="overlay")
                c.create_line(s0, cy + 1, e0 + 1, cy + 1, fill="#000000", tags="overlay")
                c.create_line(s0, cy, e0 + 1, cy, fill=col, tags="overlay")
            for s0, e0 in [(cy - gap - arm, cy - gap), (cy + gap, cy + gap + arm)]:
                c.create_line(cx - 1, s0, cx - 1, e0 + 1, fill="#000000", tags="overlay")
                c.create_line(cx + 1, s0, cx + 1, e0 + 1, fill="#000000", tags="overlay")
                c.create_line(cx, s0, cx, e0 + 1, fill=col, tags="overlay")
            if st.cursor_dot:
                c.create_rectangle(cx, cy, cx + 1, cy + 1, fill=col, outline=col, tags="overlay")

        # Bottom status bar
        name = self.gallery[self.gallery_idx].name if self.gallery else "-"
        tag = "[光标] " if st.mode == 1 else ""
        status = f"{tag}{name}  {self.gallery_idx + 1}/{max(1, len(self.gallery))}  {st.zoom * 100:.0f}%  {st.rot_deg}°"
        c.create_rectangle(0, SCREEN_H - 24, SCREEN_W, SCREEN_H, fill="#000000", stipple="gray75", outline="", tags="overlay")
        c.create_text(8, SCREEN_H - 12, text=status, anchor="w", fill="#ffffff",
                      font=("Microsoft YaHei UI", 8), tags="overlay")

        # Side telemetry panel
        state_names = {0: "ACTIVE", 1: "KEY_HOLD", 2: "WAIT", 3: "CLICK_LOCK"}
        self.lbl_mode.configure(
            text="光标模式 (IMU CURSOR)" if st.mode == 1 else "普通看图模式 (VIEW)",
            fg="#9bc8ff" if st.mode == 1 else "#ffffff",
        )
        ax, ay, az = self.shim.last_accel
        gx, gy, gz = self.shim.last_gyro
        self.lbl_telemetry.configure(
            text=(
                f"Cursor:  ({st.cursor_x:3d}, {st.cursor_y:3d})  {state_names.get(st.cursor_state, '?')}\n"
                f"Zoom:    {st.zoom * 100:5.1f}%  (abs {st.abs_scale:.3f})\n"
                f"Rotate:  {st.rot_deg}°  Drag: {st.drag_kind}\n"
                f"Tilt:    x={st.tilt_x_deg:+5.1f}° y={st.tilt_y_deg:+5.1f}°\n"
                f"Accel:   {ax:+4.2f}, {ay:+4.2f}, {az:+4.2f}\n"
                f"Gyro:    {st.gyro_dps:5.1f}°/s ({'NOISE' if self.shim.noise_enabled else 'CLEAN'})"
            )
        )
        self.lbl_event.configure(text=self.last_event_text)
        for k, badge in self.key_badges.items():
            active = k in self.keys_down
            badge.configure(bg="#3584e4" if active else "#30343a",
                            fg="#ffffff" if active else "#b6beca")


def main() -> int:
    parser = argparse.ArgumentParser(description="image_viewer-v2 Mouse->IMU Simulator")
    parser.add_argument("--image", default=DEFAULT_IMAGE, help="Initial image path")
    parser.add_argument("--self-test", action="store_true", help="Run headless verification")
    args = parser.parse_args()

    here = Path(__file__).resolve().parent
    dll = here / "iv_sim_core.dll"
    if not dll.exists():
        print(f"ERROR: missing {dll}", file=sys.stderr)
        return 1
    bridge = CoreBridge(dll)
    img_path = Path(args.image)

    if args.self_test:
        return run_self_test(bridge, img_path)

    root = tk.Tk()
    SimulatorApp(root, bridge, img_path)
    root.mainloop()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
