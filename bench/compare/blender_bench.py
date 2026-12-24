"""Headless Blender 4.x/5.x EEVEE benchmark script (cold single-shot or warm multi-view)."""

import json
import math
import os
import sys
import time
import bpy
from mathutils import Vector

argv = sys.argv[sys.argv.index("--") + 1 :] if "--" in sys.argv else []
cfg = {}
i = 0
while i < len(argv):
    key = argv[i].lstrip("-")
    val = argv[i + 1] if i + 1 < len(argv) else ""
    cfg[key] = val
    i += 2

model_path = cfg["model"]
out_dir = cfg["out-dir"]
size = int(cfg.get("size", "512"))
frames = int(cfg.get("frames", "1"))
prefix = cfg.get("prefix", "blender")
os.makedirs(out_dir, exist_ok=True)

t_start = time.perf_counter()

# Clear default scene
bpy.ops.wm.read_factory_settings(use_empty=True)
scene = bpy.context.scene

# Select EEVEE (Blender 4.2+/5.x uses BLENDER_EEVEE_NEXT or BLENDER_EEVEE)
for engine_id in ("BLENDER_EEVEE_NEXT", "BLENDER_EEVEE"):
    try:
        scene.render.engine = engine_id
        break
    except Exception:
        continue

scene.render.resolution_x = size
scene.render.resolution_y = size
scene.render.resolution_percentage = 100
scene.render.image_settings.file_format = "PNG"
scene.render.image_settings.color_mode = "RGBA"
scene.render.film_transparent = True
scene.view_settings.view_transform = "AgX"

# Moderate fair EEVEE sample count (comparable to 4x MSAA + SSAO rasterization)
if hasattr(scene, "eevee"):
    if hasattr(scene.eevee, "taa_render_samples"):
        scene.eevee.taa_render_samples = 16
    if hasattr(scene.eevee, "use_gtao"):
        scene.eevee.use_gtao = True

# Studio HDRI environment (Blender's bundled studio.exr) + subtle key/rim lights for accurate metallic/PBR reflections.
world = bpy.data.worlds.new("BenchWorld")
scene.world = world
world.use_nodes = True
nt = world.node_tree
bg = nt.nodes.get("Background")
studio_exr = os.path.join(bpy.utils.resource_path("LOCAL"), "datafiles", "studiolights", "world", "studio.exr")
if bg and os.path.isfile(studio_exr):
    env_tex = nt.nodes.new("ShaderNodeTexEnvironment")
    env_tex.image = bpy.data.images.load(studio_exr)
    nt.links.new(env_tex.outputs["Color"], bg.inputs["Color"])
    bg.inputs[1].default_value = 1.15
elif bg:
    bg.inputs[0].default_value = (0.35, 0.37, 0.40, 1.0)
    bg.inputs[1].default_value = 1.0

def add_sun(name, energy, color, rot_deg):
    ldata = bpy.data.lights.new(name=name, type="SUN")
    ldata.energy = energy
    ldata.color = color
    lobj = bpy.data.objects.new(name=name, object_data=ldata)
    scene.collection.objects.link(lobj)
    lobj.rotation_euler = tuple(math.radians(a) for a in rot_deg)

add_sun("KeyLight", 2.2, (1.0, 0.98, 0.95), (50.0, 15.0, -30.0))
add_sun("RimLight", 0.9, (0.85, 0.90, 1.0), (45.0, 0.0, 145.0))

t_imp0 = time.perf_counter()
bpy.ops.import_scene.gltf(filepath=model_path)
t_imp = (time.perf_counter() - t_imp0) * 1000.0

# Compute world bounding box
bmin = Vector((1e9, 1e9, 1e9))
bmax = Vector((-1e9, -1e9, -1e9))
for obj in scene.objects:
    if obj.type != "MESH":
        continue
    for corner in obj.bound_box:
        wc = obj.matrix_world @ Vector(corner)
        for k in range(3):
            bmin[k] = min(bmin[k], wc[k])
            bmax[k] = max(bmax[k], wc[k])

center = (bmin + bmax) * 0.5
radius = max((bmax - bmin).length * 0.5, 1e-4)

cam_data = bpy.data.cameras.new("BenchCam")
cam_data.lens_unit = "FOV"
cam_data.angle = math.radians(35.0)
cam_data.clip_start = max(radius * 0.01, 0.001)
cam_data.clip_end = radius * 100.0
cam_obj = bpy.data.objects.new("BenchCam", cam_data)
scene.collection.objects.link(cam_obj)
scene.camera = cam_obj

dist = (radius * 1.02) / math.sin(math.radians(35.0 * 0.5))
elev = math.radians(18.0)

def aim_camera(az_deg):
    az = math.radians(az_deg)
    pos = Vector((
        center.x + dist * math.cos(elev) * math.sin(az),
        center.y - dist * math.cos(elev) * math.cos(az),
        center.z + dist * math.sin(elev),
    ))
    cam_obj.location = pos
    direction = center - pos
    cam_obj.rotation_euler = direction.to_track_quat("-Z", "Y").to_euler()

frame_times_ms = []
for f_idx in range(frames):
    az = 35.0 + (360.0 * f_idx / max(frames, 1))
    aim_camera(az)
    out_file = os.path.join(out_dir, f"{prefix}_{f_idx:03d}.png")
    scene.render.filepath = out_file
    tf0 = time.perf_counter()
    bpy.ops.render.render(write_still=True)
    frame_times_ms.append((time.perf_counter() - tf0) * 1000.0)

total_ms = (time.perf_counter() - t_start) * 1000.0
peak_rss_mb = 0.0
if sys.platform == "win32":
    import ctypes
    class PMC(ctypes.Structure):
        _fields_ = [("cb", ctypes.c_ulong), ("PageFaultCount", ctypes.c_ulong),
                    ("PeakWorkingSetSize", ctypes.c_size_t), ("WorkingSetSize", ctypes.c_size_t),
                    ("QuotaPeakPagedPoolUsage", ctypes.c_size_t), ("QuotaPagedPoolUsage", ctypes.c_size_t),
                    ("QuotaPeakNonPagedPoolUsage", ctypes.c_size_t), ("QuotaNonPagedPoolUsage", ctypes.c_size_t),
                    ("PagefileUsage", ctypes.c_size_t), ("PeakPagefileUsage", ctypes.c_size_t)]
    pmc = PMC()
    pmc.cb = ctypes.sizeof(PMC)
    h = ctypes.windll.kernel32.GetCurrentProcess()
    if ctypes.windll.psapi.GetProcessMemoryInfo(h, ctypes.byref(pmc), pmc.cb):
        peak_rss_mb = pmc.PeakWorkingSetSize / (1024 * 1024)

print("BENCH_JSON:" + json.dumps({
    "engine": scene.render.engine,
    "import_ms": round(t_imp, 2),
    "frame_times_ms": [round(x, 2) for x in frame_times_ms],
    "total_ms": round(total_ms, 2),
    "peak_rss_mb": round(peak_rss_mb, 1),
}))
