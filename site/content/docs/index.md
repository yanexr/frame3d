---
title: Overview
seo: Documentation
description: Overview of Frame3D, a fast, self-contained headless 3D renderer: supported formats, desktop thumbnails, CLI, server, and libraries.
---

Frame3D is a fast, self-contained renderer that turns 3D files into images and animations without opening a 3D editor or a browser. It can also inspect model metadata (triangles, materials, textures, animations, bounds) without initializing a GPU, convert any supported format to a self-contained `.glb`, and generate 3D thumbnails in Windows File Explorer and Linux file managers.

It is built on [Google Filament](https://github.com/google/filament) and renders through Vulkan on Windows and Linux or Metal on macOS. When no GPU is available, it falls back to software Vulkan rendering on the CPU.

## Where to start

- **Desktop previews:** Add 3D thumbnails and sortable columns in Windows File Explorer or thumbnails in Linux file managers in [Desktop thumbnails](/docs/desktop/).
- **Command line:** [Install](/docs/install/) Frame3D and start with [Command line](/docs/cli/).
- **High volume or servers:** Use [Batch processing](/docs/batch/), the built-in [HTTP server](/docs/http/), or [Docker](/docs/docker/).
- **Application code:** Embed Frame3D via [Python](/docs/python/), [Node.js](/docs/node/), or [C and C++](/docs/c/).

## What it reads and writes

- **3D formats:** `.glb`, `.gltf`, `.obj` (with `.mtl`), `.fbx`, `.stl`, `.ply`, `.3mf`, `.usd`, `.usda`, `.usdc`, `.usdz`
- **Images and video:** PNG, WebP, JPEG, GIF, animated WebP and GIF, OpenEXR/PFM depth maps, and MP4/WebM video (via `ffmpeg`), up to 8192 × 8192 per view
- **Environments:** `.hdr`, `.exr`, `.ktx`, UltraHDR `.jpg`, standard `.jpg`/`.png` equirectangular images, and built-in studio environments

See [Formats and limits](/docs/formats/) for details on Draco, KTX2, material variants, and hardware requirements.

## First render

```sh
frame3d render chair.glb -o chair.webp
```

By default, Frame3D uses neutral studio lighting, a transparent background with no floor, and a three-quarter view at 256 × 256. Apply a scene preset to change lighting, backdrop, floor, and framing in one flag:

```sh
frame3d render chair.glb --preset gallery --size 1024 -o chair.webp
```

Run `frame3d presets` to list every installed preset, style, view, motion, and environment, or browse them visually in the [presets gallery](/presets/).

## How the pieces fit together

- **`frame3d`** is the command-line tool with six subcommands: `render`, `inspect`, `convert`, `batch`, `serve`, and `presets`.
- **`frame3d batch`** runs a persistent worker that reads JSONL jobs from stdin and keeps the renderer and current model in memory. The Node.js SDK wraps it.
- **`frame3d serve`** runs a built-in native HTTP/1.1 API, also packaged as the `server` and `server-swiftshader` Docker images.
- **`libframe3d`** (`frame3d.dll` on Windows, `libframe3d.so` on Linux, `libframe3d.dylib` on macOS) exposes the same engine through a C99 ABI. The Python SDK loads it directly.
- **`frame3d_thumb.dll`** provides Windows File Explorer thumbnails and metadata columns. On Linux, desktop file managers invoke `frame3d render` via a `.thumbnailer` entry.
