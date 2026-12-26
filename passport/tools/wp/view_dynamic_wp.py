"""Interactive preview of view-major dynamic wallpaper MP4s on the PC."""
from __future__ import annotations

import argparse
import json
import math
import time
import tkinter as tk
from pathlib import Path

import cv2
from PIL import Image, ImageTk

DEFAULT = Path(__file__).resolve().parent / "dynamic/takagi/dense-20/grid_0000.mp4"
if not DEFAULT.is_file():
    DEFAULT = Path(__file__).resolve().parent / "dynamic/takagi/final-v2/vits_grid5.mp4"


class Scene:
    def __init__(self, video: Path):
        self.video = video
        meta_path = video.with_suffix('.json')
        if not meta_path.is_file():
            meta_path = video.parent / 'meta.json'
        self.meta = json.loads(meta_path.read_text(encoding='utf-8-sig'))
        if self.meta.get('packing') != 'view_major':
            raise ValueError(f'Unsupported packing: {video}')
        self.nx = int(self.meta['grid_nx'])
        self.ny = int(self.meta['grid_ny'])
        self.count = int(self.meta['time_frames'])
        self.fps = float(self.meta['timeline_fps'])
        if min(self.nx, self.ny, self.count, self.fps) <= 0:
            raise ValueError(f'Invalid grid: {video}')
        self.cap = cv2.VideoCapture(str(video), cv2.CAP_FFMPEG)
        self.next_index = 0
        if not self.cap.isOpened() or int(self.cap.get(cv2.CAP_PROP_FRAME_COUNT)) != self.nx*self.ny*self.count:
            self.cap.release()
            raise ValueError(f'Cannot open video or grid frame count differs from metadata: {video}')

    def frame(self, ix: int, iy: int, t: int):
        index = (iy*self.nx+ix)*self.count+t
        if index != self.next_index:
            if not self.cap.set(cv2.CAP_PROP_POS_FRAMES, index):
                raise RuntimeError(f'Cannot seek frame {index}')
        ok, image = self.cap.read()
        if not ok:
            raise RuntimeError(f'Cannot decode frame {index}')
        self.next_index = index+1
        return image, index

    def close(self):
        self.cap.release()


class Viewer:
    def __init__(self, root, paths):
        self.root = root
        self.paths = paths
        self.scene_idx = 0
        self.scene = Scene(paths[0])
        self.gx = self.gy = 0.0
        self.auto = False
        self.paused = False
        self.position = 0.0
        self.phase = 0.0
        self.last_tick = time.monotonic()
        self.last_frame = None
        self.pressed = set()
        self.drag = None
        self.photo = None
        self.hud = True
        self.root.title('Dynamic 3D Wallpaper Preview')
        self.root.configure(bg='#111317')
        self.canvas = tk.Label(root, bg='#111317', bd=0, cursor='hand2')
        self.canvas.pack(padx=12, pady=(12, 6))
        self.status = tk.StringVar()
        self.status_label = tk.Label(root, textvariable=self.status, justify='left', bg='#1b1f26', fg='#e5e9f0', font=('Consolas', 10), padx=10, pady=7)
        self.status_label.pack(fill='x', padx=12, pady=(0,12))
        root.bind('<KeyPress>', self.on_press)
        root.bind('<KeyRelease>', lambda e: self.pressed.discard(e.keysym.lower()))
        root.bind('<FocusOut>', lambda e: self.pressed.clear())
        root.protocol('WM_DELETE_WINDOW', self.close)
        self.canvas.bind('<ButtonPress-1>', self.drag_start)
        self.canvas.bind('<B1-Motion>', self.drag_move)
        self.canvas.bind('<ButtonRelease-1>', lambda e: setattr(self, 'drag', None))
        self.canvas.bind('<Button-3>', lambda e: self.center())
        self.tick()

    def center(self):
        self.gx = self.gy = 0.0
        self.auto = False

    def drag_start(self, e):
        self.auto = False
        self.drag = (e.x, e.y, self.gx, self.gy)

    def drag_move(self, e):
        if self.drag is None:
            return
        x, y, gx, gy = self.drag
        self.gx = max(-1., min(1., gx + 2*(e.x-x)/max(1,self.canvas.winfo_width())))
        self.gy = max(-1., min(1., gy + 2*(e.y-y)/max(1,self.canvas.winfo_height())))

    def switch(self):
        if len(self.paths) > 1:
            next_idx = (self.scene_idx+1)%len(self.paths)
            replacement = Scene(self.paths[next_idx])
            self.scene.close()
            self.scene = replacement
            self.scene_idx = next_idx
            self.last_frame = None
            self.position = 0.0
            self.last_tick = time.monotonic()

    def on_press(self,e):
        key = e.keysym.lower()
        if key in self.pressed:
            return
        self.pressed.add(key)
        if key == 'escape':
            self.close()
        elif key == 'space':
            self.auto = not self.auto
        elif key == 'p':
            self.paused = not self.paused
        elif key == 'r':
            self.center()
        elif key in ('bracketleft','bracketright'):
            self.paused = True
            self.position = (int(self.position)+(-1 if key=='bracketleft' else 1))%self.scene.count
        elif key in ('tab','n'):
            self.switch()
        elif key == 'h':
            self.hud = not self.hud
            if self.hud:
                self.status_label.pack(fill='x',padx=12,pady=(0,12))
            else:
                self.status_label.pack_forget()
        elif key in ('left','right','up','down','a','d','w','s'):
            self.auto = False

    def tick(self):
        start = time.monotonic()
        dt = max(0., start-self.last_tick)
        self.last_tick = start
        s = self.scene
        if not self.paused:
            self.position = (self.position + dt*s.fps)%s.count
        if self.auto:
            self.phase += dt*1.45
            radius = .72+.28*math.sin(self.phase*.5)
            self.gx = radius*math.cos(self.phase)
            self.gy = radius*math.sin(self.phase)
        else:
            dx = int(bool(self.pressed & {'right','d'}))-int(bool(self.pressed & {'left','a'}))
            dy = int(bool(self.pressed & {'down','s'}))-int(bool(self.pressed & {'up','w'}))
            self.gx = max(-1.,min(1.,self.gx+dx*dt*2.6))
            self.gy = max(-1.,min(1.,self.gy+dy*dt*2.6))
        ix = round((self.gx+1)*.5*(s.nx-1))
        iy = round((self.gy+1)*.5*(s.ny-1))
        t = int(self.position)
        target = (ix,iy,t)
        if target != self.last_frame:
            bgr,index = s.frame(ix,iy,t)
            image = Image.fromarray(cv2.cvtColor(bgr,cv2.COLOR_BGR2RGB))
            w,h = image.size
            scale = min(1., (self.root.winfo_screenwidth()-80)/w, (self.root.winfo_screenheight()-150)/h)
            if scale < 1.:
                image = image.resize((round(w*scale),round(h*scale)),Image.Resampling.BILINEAR)
            self.photo = ImageTk.PhotoImage(image)
            self.canvas.configure(image=self.photo)
            self.last_frame = target
        self.status.set(f'{self.scene_idx+1}/{len(self.paths)}  {s.video.parent.name}/{s.video.stem}\n'
                        f'Grid ({ix+1},{iy+1}) / {s.nx}x{s.ny}   Time {t+1}/{s.count}   {t/s.fps:.2f}s   {"Paused" if self.paused else "Playing"}   {"Auto" if self.auto else "Manual"}\n'
                        'Drag / WASD: tilt   Space: orbit   P: pause   [ ]: step\nR: center   Tab: next scene   H: HUD   Esc: quit')
        self.root.after(max(1,round(1000/s.fps-(time.monotonic()-start)*1000)), self.tick)

    def close(self):
        self.scene.close()
        self.root.destroy()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('videos', nargs='*', type=Path, default=[DEFAULT], help='Grid MP4 files, each with matching JSON')
    parser.add_argument('--check', action='store_true', help='Noninteractive decode test')
    args = parser.parse_args()
    if args.check:
        for path in args.videos:
            scene = Scene(path)
            begin = time.monotonic()
            for x,y,t in [(0,0,0),(scene.nx-1,scene.ny-1,scene.count-1),(scene.nx//2,scene.ny//2,0),(scene.nx//2,scene.ny//2,1)]:
                frame,index = scene.frame(x,y,t)
                print(path.name, index, frame.shape)
            print(f'Decode/seek: {(time.monotonic()-begin)*1000:.1f} ms total')
            scene.close()
        return
    root = tk.Tk()
    Viewer(root,args.videos)
    root.mainloop()


if __name__ == '__main__':
    main()
