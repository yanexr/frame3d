# Frame3D

**Turn 3D files into images, animations, and metadata — without opening a window, a browser, or Blender.**

Frame3D is a small, native headless 3D renderer and metadata inspector. Give it a `.glb`, `.gltf`, `.obj`, `.fbx`, `.stl`, `.ply`, `.3mf`, or `.usd`/`.usdz` file and it frames, lights, and renders it to PNG, WebP, JPEG, GIF, animated WebP/GIF, or MP4/WebM (via `ffmpeg`), or converts it to a self-contained `.glb`. It runs on a GPU when one is available and falls back to CPU rendering on servers without one.

The same renderer works from the command line, in Docker, as a built-in HTTP API, from C/Python/Node.js, or as live 3D thumbnails and sortable model columns in Windows File Explorer and Linux file managers.

**[Website & Documentation](https://frame3d.dev/docs/)** · **[Presets Gallery](https://frame3d.dev/presets/)** · **[Benchmarks](https://frame3d.dev/benchmarks/)** · **[Downloads](https://frame3d.dev/download/)**

---

## Quick Start

```sh
# Render a transparent PBR cutout (256×256 by default) or apply a studio preset
frame3d render chair.glb -o chair.webp
frame3d render chair.glb --preset gallery --size 1024 -o chair.webp

# Render a looping turntable or a 2×2 diagnostic sheet (PBR, clay, wireframe, normals)
frame3d render chair.glb --motion turntable --frames 24 --fps 24 --size 512 -o spin.webp
frame3d render chair.glb --inspect-sheet --size 512 -o inspect.png

# Preview a standalone PBR material or texture folder on a sphere, tabletop, or cloth
frame3d render oak_wood.gltf --material sphere --size 720 -o oak.webp

# Inspect metadata (no GPU needed) or convert any supported format to self-contained .glb
frame3d inspect chair.glb --json
frame3d convert model.fbx -o model.glb

# High-throughput warm JSONL worker or built-in native HTTP server
frame3d batch < jobs.jsonl
frame3d serve --port 8080
```

See the [CLI reference](https://frame3d.dev/docs/cli-reference/), [Batch mode](https://frame3d.dev/docs/batch/), [HTTP server](https://frame3d.dev/docs/http/), [Material previews](https://frame3d.dev/docs/materials/), and [Data packs](https://frame3d.dev/docs/output/) for full options.

---

## Install

- **Windows:** Run [`Frame3D-Setup-windows-x64.exe`](https://github.com/yanexr/frame3d/releases/latest) to install the CLI, `frame3d.dll`, Windows File Explorer 3D thumbnails, and sortable 3D metadata columns (Triangles, Vertices, 3D Dimensions, Textures, Animations). A portable ZIP is also available with per-user thumbnails (`Install-Thumbnails.bat`, no admin required).
- **Linux:** Download `frame3d-linux-x64.tar.gz` or `frame3d-linux-arm64.tar.gz` from [Releases](https://github.com/yanexr/frame3d/releases/latest). Includes `bin/frame3d`, `lib/libframe3d.so`, `include/frame3d/frame3d_c.h`, and `./install-thumbnailer.sh` for GNOME Files, Dolphin, Nemo, and Thunar.
- **macOS (Apple Silicon):** Download `frame3d-macos-arm64.tar.gz` from [Releases](https://github.com/yanexr/frame3d/releases/latest) (native Apple Metal, no Vulkan SDK required) or use [`packaging/homebrew/frame3d.rb`](packaging/homebrew/frame3d.rb).
- **SDKs:** [C99 ABI](include/frame3d/frame3d_c.h), [Python (`bindings/python/`)](bindings/python/), and [Node.js / TypeScript (`bindings/node/`)](bindings/node/).
- **Coding agents:** `npx skills add yanexr/frame3d` installs the [skill](skills/frame3d/SKILL.md). Plain-text docs are at [frame3d.dev/llms.txt](https://frame3d.dev/llms.txt).

### Docker

```sh
docker run --rm -v "$PWD:/work" -w /work ghcr.io/yanexr/frame3d:cpu render chair.glb -o chair.webp
docker run --rm -p 8080:8080 ghcr.io/yanexr/frame3d:server
```

| Image | Uncompressed | Compressed | Purpose |
| --- | ---: | ---: | --- |
| `vulkan` | 24.0 MB | 7.5 MB | Minimal `scratch` image using the host's Vulkan GPU driver |
| `cpu` (`latest`) | 264 MB | 64.9 MB | Fast CPU rendering with Mesa `llvmpipe` and a pre-warmed shader cache |
| `cpu-swiftshader` | 30.8 MB | 9.3 MB | Smallest CPU image using Google SwiftShader (`x86_64`) |
| `server` | 264 MB | 64.9 MB | Built-in native C++ HTTP API on port `8080` (`llvmpipe` CPU) |
| `server-swiftshader` | 30.8 MB | 9.3 MB | Built-in native C++ HTTP API on port `8080` (SwiftShader CPU) |

---

## Architecture & How It Works

Most automated 3D preview pipelines either spin up a full headless web browser (Chrome + Three.js, ~2 GB container, slow cold starts) or script a desktop 3D editor (Blender, ~3+ seconds cold start). Frame3D avoids both by embedding a lightweight native rendering core and keeping everything else thin.

```text
CLI (`frame3d`) · JSONL `batch` · Native HTTP (`serve`) · Python / Node / C99 ABI · Explorer / Linux thumbnailers
                                                │
                                   Render request + JSON presets
                                                │
           Importers (glTF/GLB, OBJ, FBX, STL, PLY, 3MF, USD/USDZ) ──► Canonical glTF 2.0 scene
                                                │
                    Framing · Camera · Animation · Variants · Nodes · Stage & Style
                                                │
                                  Google Filament offscreen renderer
                             ┌──────────────────┴──────────────────┐
                   Hardware GPU (Vulkan / Metal)        Software CPU (llvmpipe / SwiftShader)
                             └──────────────────┬──────────────────┘
                                                │
                 PNG · WebP · JPEG · GIF · Animated WebP/GIF · EXR/PFM depth · GLB
```

### Key Ideas

- **One canonical scene format:** Every supported 3D format is parsed into a single in-memory glTF 2.0 representation (with path-traversal, symlink, dimension, and vertex-count guards for untrusted files). Because every format lands in the same scene graph, camera framing, presets, node isolation, styles, and `frame3d convert` to `.glb` work identically across all formats.
- **Physically-based rendering via [Google Filament](https://github.com/google/filament):** Filament is a compact, open-source C++ PBR engine developed by Google for real-time graphics. It supports modern glTF 2.0 materials (metallic/roughness, clearcoat, sheen, glass transmission, Draco/meshopt compression, KTX2/WebP textures, skinning, morph targets) without needing a browser or display server. Frame3D precompiles its 17 visual styles (clay, wireframe, normals, blueprint, depth, part masks, etc.) into a ~95 KB compressed archive at build time, so no shader compiler is shipped at runtime.
- **GPU when present, CPU when not:** On Windows and Linux, Filament renders through **Vulkan** (the cross-platform graphics API); on macOS it renders natively through **Apple Metal**. On headless servers without a GPU, the exact same Vulkan binary runs on a CPU-based Vulkan driver:
  - **Mesa `llvmpipe`** compiles Vulkan shaders into SIMD CPU instructions and ships with a pre-warmed shader cache in `cpu`/`server` for high CPU throughput and full material support.
  - **Google SwiftShader** is a much smaller CPU Vulkan driver used in `cpu-swiftshader`/`server-swiftshader` when minimal container size matters more than raw frame rate.
- **Data-driven presets:** Scene, lighting, and motion presets live as plain JSON files under [`presets/`](presets/) rather than hard-coded renderer branches. Any preset can be combined with CLI overrides or replaced with your own JSON file.
- **One shared native library:** In release builds (`-DFRAME3D_THIN_CLI=ON`), the core engine lives once in `libframe3d` (`frame3d.dll` / `libframe3d.dylib`), and the `frame3d` executable is a tiny launcher (~11 KB) calling into it. The Python SDK and Windows File Explorer extension load the same C99 ABI ([`include/frame3d/frame3d_c.h`](include/frame3d/frame3d_c.h)).

### Core Dependencies

| Component | Library | Role |
| --- | --- | --- |
| Renderer | [Google Filament](https://github.com/google/filament) (`1.81.1`) | Offscreen PBR rendering (Vulkan / Metal), glTF loading, IBL prefiltering, Draco/meshopt/KTX2 |
| 3D Importers | [`cgltf`](https://github.com/jkuhlmann/cgltf), [`ufbx`](https://github.com/ufbx/ufbx), [`TinyUSDZ`](https://github.com/lighttransport/tinyusdz) | glTF/GLB, FBX & OBJ (+ MTL), USD/USDZ; built-in parsers for STL, PLY, and 3MF |
| Images & HDRI | [`libdeflate`](https://github.com/ebiggers/libdeflate), [`libwebp`](https://chromium.googlesource.com/webm/libwebp), [`tinyexr`](https://github.com/syoyo/tinyexr) | Fast PNG/ZIP compression, still & animated WebP, OpenEXR environments & float depth |
| CLI & Config | [`CLI11`](https://github.com/CLIUtils/CLI11), [`nlohmann/json`](https://github.com/nlohmann/json) | Argument parsing, JSON presets, batch JSONL, and HTTP JSON responses |

---

## Benchmarks

`512×512` transparent RGBA PNG on `AMD Ryzen 5 3600` (6C/12T) + `AMD Radeon RX 580`. Frame3D runs `--preset product` (PCSS soft shadows, shadow catcher, GTAO ambient occlusion, 4× MSAA); Three.js writes PNG via `canvas.toDataURL()` without shadows or SSAO. Full methodology, versions, and side-by-side renders live at **[frame3d.dev/benchmarks](https://frame3d.dev/benchmarks/)** and in [`bench/compare/`](bench/compare/).

### Hardware GPU (`512×512` RGBA PNG)

| Model | Frame3D | Three.js + Chrome | F3D 4.0 | Blender 5.3 EEVEE |
| --- | ---: | ---: | ---: | ---: |
| `DamagedHelmet.glb` — warm | **7.5 ms** (134 FPS) | 8.3 ms (121 FPS) | 51.7 ms (19 FPS) | 143.6 ms (7 FPS) |
| `ToyCar.glb` — warm | **8.7 ms** (115 FPS) | 9.5 ms (106 FPS) | 36.2 ms (28 FPS) | 208.2 ms (5 FPS) |
| `AntiqueCamera.glb` — warm | **8.1 ms** (124 FPS) | 7.4 ms (135 FPS) | 29.6 ms (34 FPS) | 131.2 ms (8 FPS) |
| `torus-524k.glb` (524K tris) — warm | **12.0 ms** (83 FPS) | 7.4 ms (136 FPS) | 34.6 ms (29 FPS) | 174.3 ms (6 FPS) |
| `DamagedHelmet.glb` — cold CLI | **263 ms** | 1,817 ms | 771 ms | 3,350 ms |

### CPU-Only Docker (`--cpus=4`, `512×512` RGBA PNG, Warm)

| Container | Size (Uncomp / Gzip) | `DamagedHelmet` | `ToyCar` | `AntiqueCamera` | `torus-524k` |
| --- | ---: | ---: | ---: | ---: | ---: |
| **Frame3D (`cpu`, llvmpipe)** | **264 MB / 64.9 MB** | **73.6 ms** (13.6 FPS) | **183.9 ms** (5.4 FPS) | **58.3 ms** (17.2 FPS) | **227.3 ms** (4.4 FPS) |
| F3D 4.0 (`llvmpipe`) | 820 MB / 189.4 MB | 333.7 ms (3.0 FPS) | 258.5 ms (3.9 FPS) | 168.2 ms (5.9 FPS) | 356.4 ms (2.8 FPS) |
| Three.js + Chromium (`SwiftShader`) | 2.11 GB / 493.5 MB | 122.8 ms (8.1 FPS) | 908.2 ms (1.1 FPS) | 121.2 ms (8.3 FPS) | 528.0 ms (1.9 FPS) |

---

## Build & Test

Run the full Linux test suite (CLI, native HTTP server, C++ core, C ABI, Python SDK, and Node SDK) in Docker:

```sh
docker build --target test -t frame3d:test .
```

Native CMake builds require C++20, Filament `1.81.1`, `CLI11`, `nlohmann_json`, `libdeflate`, `libwebp`, `cgltf`, `ufbx`, `tinyexr`, and optionally `TinyUSDZ`. Pass `-DFRAME3D_THIN_CLI=ON -DFRAME3D_LTO=ON` for minimal release builds, and `-DFRAME3D_BUILD_WIN_THUMBNAILER=ON` on Windows to also build `frame3d_thumb.dll`. See [`.github/workflows/ci.yml`](.github/workflows/ci.yml) for exact Linux, macOS, and Windows build commands.
