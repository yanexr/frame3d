---
title: Docker
seo: Render 3D models in Docker without a GPU
description: Minimal Docker images for headless GPU rendering, CPU rendering, and the built-in 3D rendering HTTP API.
---

| Image | Uncompressed | Compressed | Contents |
| --- | ---: | ---: | --- |
| `{{image}}:vulkan` | 24.0 MB | 7.5 MB | Minimal `scratch` image using the host's Vulkan GPU driver |
| `{{image}}:cpu-swiftshader` | 30.8 MB | 9.3 MB | CPU rendering with Google SwiftShader (`x86_64`) |
| `{{image}}:cpu` (`:latest`) | 264 MB | 64.9 MB | CPU rendering with Mesa llvmpipe and a pre-warmed shader cache |
| `{{image}}:server` | 264 MB | 64.9 MB | Built-in HTTP server on port 8080 (llvmpipe CPU) |
| `{{image}}:server-swiftshader` | 30.8 MB | 9.3 MB | Built-in HTTP server on port 8080 (SwiftShader CPU) |

`:latest` aliases `:cpu`. Each release also publishes major-pinned tags (`2-cpu`, `2-server`, …) and exact version tags (`2.0.0-cpu`, `2.0.0-server`, …) for production pinning.

## Choosing an image

- **CPU server, best speed and full PBR support:** `cpu` (or `latest`, Mesa llvmpipe). Supports all glTF materials including glass transmission and ships a pre-warmed shader cache.
- **CPU server, smallest container:** `cpu-swiftshader`. Suitable for standard PBR, CAD, STL, and 3MF when image size matters more than frame rate (`x86_64` only).
- **Linux host with a GPU:** `vulkan`. Contains only Frame3D and uses the host's Vulkan driver.
- **Ready-to-run HTTP API:** `server` or `server-swiftshader`. Both run `frame3d serve` directly. See [HTTP server](/docs/http/).

## Running CLI commands

The CLI images use `frame3d` as their entrypoint. Mount your working directory and pass any `frame3d` command:

```sh
docker run --rm -v "$PWD:/work" -w /work {{image}}:cpu render model.glb --preset gallery -o model.webp
docker run --rm -v "$PWD:/work" -w /work {{image}}:cpu inspect model.glb --json
```

Containers run as an unprivileged user (UID `65532`). If your output directory is not writable by that UID, pass `--user "$(id -u):$(id -g)"`.

## Batch mode in a container

Keep stdin open with `-i` to stream JSONL jobs into a single container:

```sh
docker run --rm -i -v "$PWD:/work" -w /work {{image}}:cpu batch < jobs.jsonl
```

## Using a host GPU

On Linux with an AMD or Intel GPU, expose `/dev/dri` and the host's Vulkan ICD files to `vulkan`:

```sh
docker run --rm --device /dev/dri \
  -v /usr/share/vulkan/icd.d:/usr/share/vulkan/icd.d:ro \
  -v "$PWD:/work" -w /work {{image}}:vulkan render model.glb -o model.webp
```

Ensure the driver libraries referenced by the ICD files are accessible inside the container. On NVIDIA hosts, use the NVIDIA Container Toolkit with `--gpus all`. Pass `--json` to verify which adapter Frame3D selected.

## Controlling CPU threads

The `llvmpipe` images default to 4 render threads. Adjust `LP_NUM_THREADS` alongside Docker's `--cpus` limit:

```sh
docker run --rm --cpus 8 -e LP_NUM_THREADS=8 -v "$PWD:/work" -w /work {{image}}:cpu render model.glb -o model.webp
```

## Building images locally

All targets live in [`Dockerfile`]({{github}}/blob/main/Dockerfile):

```sh
docker build --target cpu -t frame3d:cpu .
docker build --target cpu-swiftshader -t frame3d:cpu-swiftshader .
docker build --target runtime -t frame3d:vulkan .
docker build --target server -t frame3d:server .
```
