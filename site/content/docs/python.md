---
title: Python
seo: Render 3D models in Python
description: Render, inspect, and convert 3D models in-process from Python via libframe3d.
---

The Python package is a zero-dependency `ctypes` binding to `libframe3d` (`frame3d.dll` on Windows, `libframe3d.so` on Linux, `libframe3d.dylib` on macOS). Rendering runs in-process without spawning subprocesses or writing temporary files. Requires Python 3.10 or newer.

## Install

Platform wheels (including the bundled native library and presets for Linux x64/arm64, macOS Apple Silicon, and Windows x64) are attached to each release on [GitHub Releases]({{releases}}):

```sh
pip install https://github.com/yanexr/frame3d/releases/latest/download/<wheel-name>.whl
```

You can also install the pure-Python wrapper directly from the repository alongside any desktop release bundle:

```sh
pip install "git+{{github}}#subdirectory=bindings/python"
```

If `libframe3d` is not bundled in the wheel or on your system library path, set `FRAME3D_LIB` to point to it:

```sh
export FRAME3D_LIB=/opt/frame3d/lib/libframe3d.so
```

## Inspect and convert

```python
import frame3d

# Header-first summary (no GPU init)
info = frame3d.quick_info("chair.glb")
print(info.triangle_count, info.vertex_count, info.bounds_size)

# Full metadata (matches `frame3d inspect --json`; pass fast=True for header-first mode)
full = frame3d.inspect("chair.glb")
print([clip["name"] for clip in full["clips"]])

# Convert any supported format to a self-contained GLB
with frame3d.Asset.load("chair.fbx") as asset:
    glb_bytes = asset.to_glb()
```

For in-memory buffers, use `frame3d.Asset.from_bytes(data, label="chair.glb")`, `frame3d.inspect_bytes(data, label="chair.glb")`, and `frame3d.quick_info_bytes(data, label="chair.glb")`.

## Render

```python
import frame3d

with frame3d.Renderer() as renderer, frame3d.Asset.load("chair.glb") as chair:
    print(renderer.adapter)

    # Save directly to disk
    renderer.render_file(chair, "chair.webp", size=512, preset="gallery")

    # Render encoded bytes (png, webp, jpg, gif)
    png = renderer.render_bytes(chair, format="png", size=256, style="clay", transparent=True)

    # Render raw RGBA8 pixels for Pillow or NumPy
    image = renderer.render_rgba(chair, size=(800, 600), projection="perspective", fov=30)
    pil = image.to_pil()       # requires Pillow
    arr = image.to_numpy()     # requires NumPy, shape (600, 800, 4)
```

Reuse a single `Renderer` instance across renders to avoid re-initializing the GPU device. Create, use, and close a `Renderer` on the same thread.

### Material previews and animations

```python
# Material swatch
with frame3d.Asset.load_material("oak_wood.gltf", shape="sphere", tiles=1.5) as mat:
    renderer.render_file(mat, "oak.webp", size=720)

# Animated turntable WebP or GIF
frames = [renderer.render_rgba(chair, size=512, azimuth=a, lock_camera_pivot=True) for a in range(0, 360, 15)]
webp_anim = frame3d.encode_animation(frames, format="webp", fps=24, quality=85)
```

## Common render arguments

| Argument | Default | Notes |
| --- | --- | --- |
| `size` | `256` | Square edge or `(width, height)` |
| `preset`, `lighting`, `view` | `None` | Built-in preset name or path to a custom `.json` preset |
| `azimuth`, `elevation`, `zoom`, `padding` | `35`, `22`, `1.0`, `1.12` | Orbit camera framing |
| `projection`, `fov` | `"orthographic"`, `35` | Camera projection |
| `camera` | `None` | `{"position": …, "target": …, "up": …, "fov": …}` |
| `style` | `"pbr"` | Any [surface style](/docs/presets/#surface-styles) |
| `floor`, `floor_reflection`, `floor_texture` | `"none"` | Ground plane configuration |
| `backdrop`, `background`, `transparent` | `"solid"`, transparent | Backdrop mode and background color `(r, g, b, a)` in linear `[0, 1]` |
| `environment`, `indirect_intensity`, `indirect_rotation` | `"procedural:neutral"` | Path to `.hdr`/`.exr`/`.ktx`/`.jpg` or `procedural:<name>` |
| `clip`, `time`, `variant`, `nodes`, `scene` | | Indices from `asset.info()` |
| `explode`, `explode_mode`, `object_rotation` | | Assembly explosion and model rotation |
| `tone_mapper`, `exposure`, `contrast`, `saturation`, `msaa`, `ssao`, `bloom`, `vignette`, `dof` | PBR Neutral, 0 EV, 4× MSAA | Post-processing |

## Errors

Failures raise `frame3d.Frame3DError` with the library error message and numeric `status` code.
