"""Render an indexed SHARP view grid directly to All-I MP4, no frame files."""
from __future__ import annotations

import argparse
import json
import queue
import subprocess
import threading
import time
from pathlib import Path

import imageio_ffmpeg
import numpy as np
import torch
from sharp.utils import camera, color_space
from sharp.utils.gaussians import load_ply
from gsplat.rendering import rasterization
from render_wallpaper_grid import make_cropped_intrinsics


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--ply', type=Path, required=True)
    parser.add_argument('--out-dir', type=Path, required=True)
    parser.add_argument('--width', type=int, required=True)
    parser.add_argument('--height', type=int, required=True)
    parser.add_argument('--crop-cx', type=float, default=.5)
    parser.add_argument('--crop-cy', type=float, default=.5)
    parser.add_argument('--zoom', type=float, default=1.06)
    parser.add_argument('--max-disparity', type=float, default=.042)
    parser.add_argument('--grid-nx', type=int, default=200)
    parser.add_argument('--grid-ny', type=int, default=200)
    parser.add_argument('--max-tilt-deg', type=float, default=20.)
    parser.add_argument('--batch-size', type=int, default=8)
    parser.add_argument('--threads', type=int, default=12)
    parser.add_argument('--benchmark', type=int, default=0, help='Render and encode only this many frames to estimate throughput')
    args = parser.parse_args()
    args.out_dir.mkdir(parents=True,exist_ok=True)
    device=torch.device('cuda')
    torch.set_num_threads(4)
    gaussians,metadata=load_ply(args.ply)
    sw,sh=map(int,metadata.resolution_px)
    f=float(metadata.focal_length_px)
    intrinsics=torch.tensor([[f,0,(sw-1)/2,0],[0,f,(sh-1)/2,0],[0,0,1,0],[0,0,0,1]],device=device,dtype=torch.float32)
    common=dict(screen_extrinsics=torch.eye(4), screen_intrinsics=intrinsics,screen_resolution_px=(sw,sh),focus_depth_quantile=.1,min_depth_focus=2.,lookat_mode='point')
    tmp=camera.PinholeCameraModel(gaussians,**common)
    focus=max(tmp.min_depth_focus,tmp.depth_quantiles.focus)
    lookat=((args.crop_cx-.5)*(sw-1)/f*focus,(args.crop_cy-.5)*(sh-1)/f*focus,focus)
    model=camera.PinholeCameraModel(gaussians,**common,lookat_point=lookat)
    offset=camera.compute_max_offset(gaussians,camera.TrajectoryParams(max_disparity=args.max_disparity),(sw,sh),f)
    xs=np.linspace(-float(offset[0]),float(offset[0]),args.grid_nx)
    ys=np.linspace(-float(offset[1]),float(offset[1]),args.grid_ny)
    out_k,_=make_cropped_intrinsics(f,(sw,sh),(args.width,args.height),(args.crop_cx,args.crop_cy),args.zoom,device)
    g=gaussians.to(device)
    total=args.grid_nx*args.grid_ny
    limit=min(total,args.benchmark) if args.benchmark else total
    path=args.out_dir / ('benchmark.mp4' if args.benchmark else args.out_dir.name+'_grid.mp4')
    command=[imageio_ffmpeg.get_ffmpeg_exe(),'-hide_banner','-loglevel','error','-y','-f','rawvideo','-pixel_format','rgb24','-video_size',f'{args.width}x{args.height}','-framerate','30','-i','pipe:0','-c:v','libx264','-profile:v','high','-pix_fmt','yuv420p','-preset','veryfast','-crf','18','-g','1','-keyint_min','1','-bf','0','-refs','1','-sc_threshold','0','-threads',str(args.threads),'-movflags','+faststart','-an',str(path)]
    proc=subprocess.Popen(command,stdin=subprocess.PIPE)
    pending=queue.Queue(maxsize=2)
    writer_error=[]
    def write_batches():
        try:
            while True:
                batch=pending.get()
                if batch is None:
                    break
                proc.stdin.write(batch.tobytes())
        except Exception as exc:
            writer_error.append(exc)
        finally:
            proc.stdin.close()
    writer=threading.Thread(target=write_batches,daemon=True)
    writer.start()
    def enqueue(item):
        while not writer_error:
            try:
                pending.put(item,timeout=.5)
                return
            except queue.Full:
                continue
        raise RuntimeError('Encoder failed') from writer_error[0]
    start=time.monotonic()
    min_alpha=1.
    try:
        with torch.inference_mode():
            for i in range(0,limit,args.batch_size):
                ids=range(i,min(i+args.batch_size,limit))
                views=torch.stack([model.compute(torch.tensor([xs[j%args.grid_nx],ys[j//args.grid_nx],0.],dtype=torch.float32)).extrinsics for j in ids]).to(device)
                ks=out_k[:3,:3].expand(len(views),-1,-1).contiguous()
                rgb,alpha,_=rasterization(means=g.mean_vectors[0],quats=g.quaternions[0],scales=g.singular_values[0],opacities=g.opacities[0],colors=g.colors[0],viewmats=views,Ks=ks,width=args.width,height=args.height,render_mode='RGB',rasterize_mode='classic',absgrad=False,packed=False,eps2d=0.)
                if metadata.color_space=='linearRGB':
                    rgb=color_space.linearRGB2sRGB(rgb.permute(0,3,1,2)).permute(0,2,3,1)
                min_alpha=min(min_alpha,float(alpha.amin().item()))
                frames=(rgb.clamp(0,1)*255).round().to(torch.uint8).contiguous().cpu().numpy()
                enqueue(frames)
                done=i+len(views)
                if done==limit or done%max(args.batch_size,400)==0 or i==0:
                    elapsed=time.monotonic()-start
                    print(f'{done}/{limit} {done/elapsed:.1f} fps, ETA {(limit-done)*elapsed/done/60:.1f} min, VRAM {torch.cuda.max_memory_reserved()/2**30:.2f} GiB',flush=True)
        enqueue(None)
        writer.join()
        if proc.wait()!=0 or writer_error:
            raise RuntimeError('FFmpeg failed')
    except BaseException:
        proc.terminate()
        proc.wait()
        raise
    elapsed=time.monotonic()-start
    print(f'Done {limit} frames in {elapsed:.1f}s ({limit/elapsed:.2f} fps); {path.stat().st_size/2**20:.2f} MiB; min alpha {min_alpha:.4f}',flush=True)
    if not args.benchmark:
        meta={'type':'static_grid','orientation':'portrait' if args.height>args.width else 'landscape','width':args.width,'height':args.height,'grid_nx':args.grid_nx,'grid_ny':args.grid_ny,'center_idx':(args.grid_ny//2)*args.grid_nx+args.grid_nx//2,'max_tilt_deg':args.max_tilt_deg,'fps':30,'source_resolution':[sw,sh],'crop_center_norm':[args.crop_cx,args.crop_cy],'zoom':args.zoom,'max_disparity':args.max_disparity,'min_alpha':round(min_alpha,4),'render_seconds':elapsed,'all_i':True,'packing':'row_major'}
        (args.out_dir/'meta.json').write_text(json.dumps(meta,indent=2)+'\n')


if __name__=='__main__':
    main()
