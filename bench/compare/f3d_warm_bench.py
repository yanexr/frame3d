"""Warm in-process F3D v4.0.1 (libf3d) benchmark for fair apples-to-apples warm comparison."""

import json
import os
import sys
import time
from pathlib import Path

args = {}
i = 1
while i < len(sys.argv):
    args[sys.argv[i].lstrip("-")] = sys.argv[i + 1]
    i += 2

if "f3d-py-dir" in args and args["f3d-py-dir"]:
    sys.path.insert(0, args["f3d-py-dir"])
import f3d  # noqa: E402

model = args["model"]
out_dir = Path(args["out-dir"])
out_dir.mkdir(parents=True, exist_ok=True)
size = int(args.get("size", "512"))
frames = int(args.get("frames", "24"))
prefix = args.get("prefix", "f3d_warm")
hdri_file = args.get("hdri", "")

t_start = time.perf_counter()
f3d.Engine.autoload_plugins()
eng = f3d.Engine.create(offscreen=True)
eng.window.size = (size, size)
opts = {
    "render.hdri.ambient": True,
    "render.effect.antialiasing.mode": "fxaa",
    "render.effect.tone_mapping": True,
    "render.effect.ambient_occlusion": True,
    "render.grid.enable": False,
    "render.show_edges": False,
    "ui.axis": False,
    "ui.filename": False,
    "ui.hdri_filename": False,
}
if hdri_file:
    opts["render.hdri.file"] = hdri_file
eng.options.update(opts)

t_imp0 = time.perf_counter()
eng.scene.add(model)
t_imp = (time.perf_counter() - t_imp0) * 1000.0

cam = eng.window.camera
cam.reset_to_bounds()
cam.azimuth(35.0)
cam.elevation(18.0)

frame_times_ms = []
step_az = 360.0 / max(frames, 1)
for f_idx in range(frames):
    if f_idx > 0:
        cam.azimuth(step_az)
    tf0 = time.perf_counter()
    img = eng.window.render_to_image(True)  # True = no_background (transparent RGBA)
    img.save(str(out_dir / f"{prefix}_{f_idx:03d}.png"))
    frame_times_ms.append((time.perf_counter() - tf0) * 1000.0)

total_ms = (time.perf_counter() - t_start) * 1000.0
print("BENCH_JSON:" + json.dumps({
    "import_ms": round(t_imp, 2),
    "frame_times_ms": [round(x, 2) for x in frame_times_ms],
    "total_ms": round(total_ms, 2),
}))
