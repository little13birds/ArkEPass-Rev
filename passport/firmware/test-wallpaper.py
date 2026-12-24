"""Run in an isolated directory, never touch the actual SD or application data."""
from pathlib import Path
import json, os, shutil, subprocess, tempfile
root = Path(__file__).resolve().parents[1]
app = root / "upstream/epass-applications/applications/wallpaper_3d"
zig = root / "build/zig/ziglang/zig.exe"
cc = [str(zig), "cc"] if os.name == "nt" and zig.exists() else [os.environ.get("CC","cc")]
config = json.loads((app/"appconfig.json").read_text(encoding="utf8"))
assert config["executable"]["file"] == f"wallpaper_3d-v{config['app_ver']}"
assert config["executable"]["file"] in (app/"CMakeLists.txt").read_text(encoding="utf8")
assert config["uuid"] in (app/"src/asset/wp_session.h").read_text(encoding="utf8")
with tempfile.TemporaryDirectory(dir=root/"build") as temp:
    base = Path(temp).resolve()
    sd = base/"sd"
    assets = sd/"assets"
    nand = base/"nand"
    for d in (assets,nand,sd/"wallpaper/old"):
        d.mkdir(parents=True)
    def add(where, obj):
        where.mkdir()
        (where/"epconfig.json").write_text(json.dumps(obj), encoding="utf8")
        return where
    def media(folder, file):
        (folder/file).write_bytes(b"fixture")
    def package(i, file):
        return dict(version=2,uuid=f"01234567-1234-abcd-abcd-{i:012d}",loop=dict(file=file))
    v1 = package(1,"loop.mp4")
    v1["version"] = 1
    media(add(nand/"stock",v1),"loop.mp4")
    v1["uuid"] = v1["uuid"].upper()
    media(add(assets/"same-id",v1),"loop.mp4")
    for i,clockwise in enumerate([True,False]):
        obj = package(2+i,"grid.mp4")
        obj["loop"]["view_grid"] = dict(columns=41,rows=41,rotated_clockwise=clockwise)
        if i: obj["loop"]["audio"] = {"file":"ambient.m4a"}
        d = add(assets/f"grid{i}",obj)
        media(d,"grid.mp4")
        media(d,"ambient.m4a")
    for i,audio in enumerate([True,dict(file="music.m4a"),dict(file="missing.m4a")]):
        obj = package(4+i,"v.mp4")
        obj["loop"]["audio"] = audio
        d = add(assets/f"audio{i}",obj)
        media(d,"v.mp4")
        media(d,"music.m4a")
    media(assets,"outside.mp4")
    add(assets/"escape",package(7,"../outside.mp4"))
    add(assets/"missing",package(8,"missing.mp4"))
    for i,g in enumerate([dict(columns=2,rows=2,center=4),dict(columns=1.5,rows=6)]):
        obj = package(9+i,"g.mp4")
        obj["loop"]["view_grid"] = g
        media(add(assets/f"bad{i}",obj),"g.mp4")
    for name in ("old/grid","flat"):
        (sd/f"wallpaper/{name}.mp4").write_bytes(b"legacy")
        meta = "old/meta" if "/" in name else name
        (sd/f"wallpaper/{meta}.json").write_text('{"grid_nx":3,"grid_ny":3}')
    exe = base/("test.exe" if os.name == "nt" else "test")
    subprocess.run(cc+["-std=c11","-Wall","-Wextra","-Werror",'-DWP_SD="sd"','-DWP_NAND="nand"',
        '-DWP_SESSION_PATH="session"','-DWP_DESKTOP_PATH="choice"',
        "-I"+str(app.parent/"common/epass_storage"),str(app/"src/asset/wp_session.c"),
        "-I"+str(app/"src"),"-I"+str(app/"vendor/cjson"),str(app/"src/wp_library.c"),
        str(app/"src/asset/wp_asset.c"),str(app/"vendor/cjson/cJSON.c"),str(app/"tests/catalog.c"),
        "-lm","-o",str(exe)],check=True,cwd=base)
    subprocess.run([str(exe)],cwd=base,check=True)

    samples = [root/"upstream/drm_app_neo/assets/fallback"]
    for name in ("native-grid-wallpaper-samples","wallpaper-audio-samples"):
        samples.extend(p.parent for p in (root/"build"/name).rglob("epconfig.json"))
    if len(samples) == 5:
        real = base/"real"
        (real/"sd/assets").mkdir(parents=True)
        for i,src in enumerate(samples):
            dst = real/"sd/assets"/str(i)
            dst.mkdir()
            for file in src.iterdir():
                if file.is_file():
                    try:
                        os.link(file,dst/file.name)
                    except OSError:
                        shutil.copyfile(file,dst/file.name)
        subprocess.run([str(exe),"samples"],cwd=real,check=True)
