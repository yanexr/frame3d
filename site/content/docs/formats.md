---
title: Formats and limits
seo: Supported 3D formats: GLB, FBX, OBJ, STL, USD
description: Supported 3D model, image, video, and environment formats, hardware requirements, and current limitations.
---

## 3D models

| Format | Notes |
| --- | --- |
| `.glb`, `.gltf` | glTF 2.0 with Draco and meshopt geometry compression, WebP and KTX2 textures, skinning, morph targets, animations, material variants, transmission, clearcoat, sheen, and standard PBR extensions |
| `.obj` | Geometry with `.mtl` materials and external textures |
| `.fbx` | Binary and ASCII |
| `.stl` | Binary and ASCII |
| `.ply` | Meshes including vertex colors |
| `.3mf` | Single meshes and multi-color assemblies |
| `.usd`, `.usda`, `.usdc`, `.usdz` | OpenUSD meshes, transforms, `UsdPreviewSurface` PBR materials, and embedded USDZ textures |

All importers normalize into a single internal glTF 2.0 scene representation, so presets, styles, camera framing, node isolation, and `frame3d convert` behave identically across formats.

## Images, video, and data passes

- **Still images:** PNG, WebP, JPEG, GIF (8-bit sRGB; PNG and WebP support straight alpha)
- **Animations and video:** animated WebP and GIF (built-in), MP4 and WebM (piped to `ffmpeg` when installed on `PATH`)
- **Metric depth:** 32-bit float PFM and OpenEXR (`.exr`) in `--data-pack`
- **Maximum output resolution:** 8192 × 8192 pixels per view
- **Maximum input texture size:** 8192 × 8192 (or 16384 × 8192 for equirectangular environment images)

## Environments

Radiance `.hdr`, OpenEXR `.exr`, prefiltered Filament `.ktx` (+ optional `.sh.txt`), UltraHDR `.jpg`, standard equirectangular `.jpg`/`.png`, and built-in procedural studios (`procedural:<name>`). Bundled image environments include `photo-studio`, `overcast`, and `warm-loft`, alongside pre-baked `neutral`, `gallery`, and `showroom` cubemaps.

## Graphics backends

- **GPU:** Vulkan 1.1+ on Windows and Linux; Apple Metal on macOS (Apple Silicon).
- **CPU:** Mesa `llvmpipe` (full PBR support including transmission) or Google SwiftShader (minimal container footprint; no glass transmission).

With `--device auto` (the default), Frame3D selects a hardware GPU when one is available and falls back to CPU Vulkan otherwise.

## Limitations

- **`.blend` files** are not read directly. Export from Blender to `.glb`/`.gltf` or `.usd`/`.usdz` first.
- **`wireframe` and `clay-wire` styles** skip mesh primitives compressed with Draco.
- **macOS Finder thumbnails** are not currently provided (macOS Quick Look handles `.usdz` natively).
- **Windows Explorer sortable columns** require a one-time administrator elevation to register the system property schema; thumbnails alone can be installed per-user without elevation.
