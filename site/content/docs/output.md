---
title: Sheets, animation, and passes
seo: Turntable animations, contact sheets, and depth passes
description: Contact sheets, diagnostic sheets, animated turntables, glTF animations, exploded views, and multi-pass data packs.
---

## Sheets

Sheets combine multiple labeled views into a single image. `--size` controls the resolution of each individual tile.

```sh
# 4-view contact sheet (front, three-quarter, right, back)
frame3d render model.glb --contact-sheet -o views.png

# Custom selection of views
frame3d render model.glb --contact-sheet --view front --view top --view isometric -o views.png

# 2 × 2 diagnostic sheet (PBR, clay, clay-wire, normals)
frame3d render model.glb --inspect-sheet --size 512 -o inspect.png

# 6-view orthographic sheet (front, right, back, left, top, bottom)
frame3d render model.glb --ortho-sheet --size 400 -o ortho.png
```

## Animated turntables and video

Render a looping animation directly to `.webp` or `.gif` (built in), or `.mp4` / `.webm` (when `ffmpeg` is available on `PATH`):

```sh
frame3d render model.glb --motion turntable --frames 24 --fps 24 --size 512 -o spin.webp
frame3d render model.glb --motion turntable --frames 36 --fps 24 --size 512 -o spin.mp4
```

To write individual numbered frames (`frame-0000.webp`, `frame-0001.webp`, …), use `--output-dir` instead of `-o`:

```sh
frame3d render model.glb --motion turntable --frames 36 --format webp --output-dir spin
```

### Motion presets

| Motion | Camera path |
| --- | --- |
| `turntable` | Orbits the camera one full 360° turn around the model |
| `spin` | Rotates the model 360° under a fixed camera and fixed studio lighting |
| `orbit-grid` | Multiple elevation rings with shared framing for [360° viewers](/docs/turntable/) |
| `showcase` | Gentle horizontal and vertical sweep |
| `pendulum` | Level side-to-side swing |
| `crane` | Rises from 4° to 66° while orbiting |
| `push-in` | Moves smoothly closer along the viewing axis |
| `reveal` | Rises and zooms in with easing |
| `explode` | Holds the camera steady while mesh parts separate, pause, and reassemble |

During sequences, Frame3D locks a single 3D pivot across all frames so the subject never jitters.

## Skeletal and morph animations

List authored clips with `frame3d inspect`, then sample a single timestamp or render the full clip:

```sh
frame3d render character.glb --clip "Armature|Walk" --time 0.5 -o pose.webp
frame3d render character.glb --clip "Armature|Walk" --frames 36 --fps 24 -o walk.webp
frame3d render character.glb --clip "Armature|Walk" --start-time 0.5 --end-time 1.5 --frames 24 --fps 24 -o walk-slice.webp
```

When `--frames` is used with a clip, frames are spaced evenly across the full clip duration, or between `--start-time` and `--end-time` when specified. Both skeletal skinning and morph targets are supported.

## Variants and part isolation

Select glTF material variants (`KHR_materials_variants`) by name or index:

```sh
frame3d render shoe.glb --variant midnight -o midnight.webp
```

Isolate one or more scene nodes (and their subtrees) with repeatable `--node` or `--node-index` flags. Use `frame3d inspect --json` to discover node names and indices:

```sh
frame3d render engine.glb --node Piston --node Crankshaft -o moving-parts.webp
```

## Exploded views

Separate multi-part assemblies along a chosen axis with `--explode` and `--explode-mode` (`radial`, `axial`, `vertical`, `horizontal`):

```sh
frame3d render assembly.glb --explode 0.5 --explode-mode radial -o exploded.webp
```

Mesh nodes separate relative to the assembly center; a single fused mesh stays intact. The `exploded` scene preset sets this up automatically.

## Multi-pass data packs

`--data-pack` renders aligned passes from the exact same camera into `--output-dir` for computer vision, synthetic datasets, and compositing:

```sh
frame3d render model.glb --preset product --data-pack --depth-format both --size 512 --output-dir pack
```

| File | Contents |
| --- | --- |
| `rgb.png` | Color render (follows `--format`, e.g., `webp` or `jpg`) |
| `depth.png` | 8-bit near-white visualization of linear camera-forward Z |
| `depth.pfm` | 32-bit float forward Z in scene units (`0` = background), when `--depth-format` is `pfm` or `both` |
| `depth.exr` | 32-bit float single-channel OpenEXR depth, when `--depth-format` is `exr` or `both` |
| `normals.png` | World-space surface normals mapped from `[-1, 1]` to `[0, 255]` |
| `part-id.png` | Flat unique RGB color per mesh part (unaliased) |
| `camera.json` | Camera extrinsics, intrinsics (`fx`, `fy`, `cx`, `cy`), clip planes, depth range, and part color lookup table |

Diagnostic passes render opaque model geometry without studio floors or backdrops. When combined with `--motion` or `--view`, each frame is prefixed with `frame-0000-`, `frame-0001-`, and so on.

Example `camera.json`:

```json
{
  "model": "lubricant_spray_4k.gltf",
  "depth_encoding": {
    "axis": "camera_forward",
    "units": "scene",
    "background": 0,
    "levels": 16777215,
    "quantization_range": "camera_clip_planes",
    "preview": "near_white"
  },
  "frames": [
    {
      "frame": 0,
      "rgb": "rgb.png",
      "depth": "depth.png",
      "depth_z": "depth.pfm",
      "normals": "normals.png",
      "part_id": "part-id.png",
      "camera": {
        "projection": "perspective",
        "width": 256, "height": 256,
        "position": [0.211, 0.181, 0.312],
        "target": [-0.001, 0.079, -0.002],
        "up": [-0.145, 0.966, -0.215],
        "fov_y_degrees": 32.0,
        "fx": 446.39, "fy": 446.39, "cx": 128.0, "cy": 128.0,
        "near": 0.133, "far": 3.713,
        "depth_near": 0.339, "depth_far": 0.446
      }
    }
  ],
  "parts": [
    { "part": 0, "node": 0, "name": "lubricant_spray_pipe", "color": "#800000" },
    { "part": 1, "node": 1, "name": "lubricant_spray_tape", "color": "#008000" },
    { "part": 2, "node": 2, "name": "lubricant_spray_tin", "color": "#808000" }
  ]
}
```
