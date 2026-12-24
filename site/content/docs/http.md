---
title: HTTP server
seo: HTTP API to render and convert 3D models
description: Built-in native HTTP/1.1 API for rendering, inspecting, and converting uploaded 3D models.
---

`frame3d serve` starts a built-in native C++ HTTP/1.1 server with an eagerly initialized in-process renderer and a configurable content-hashed in-memory asset cache (default 64 MB). No Python or Node.js runtime is required.

The `server` (llvmpipe, 64.9 MB compressed) and `server-swiftshader` (SwiftShader, 9.3 MB compressed) Docker images run `frame3d serve` on port `8080`.

```sh
# Locally
frame3d serve --port 8080

# Or in Docker
docker run --rm -p 8080:8080 {{image}}:server
```

## Endpoints

| Method | Path | Returns |
| --- | --- | --- |
| `POST` | `/render` | Rendered image or animation (`image/webp`, `image/png`, `image/jpeg`, `image/gif`, or `application/octet-stream` for `rgba`) |
| `POST` | `/inspect` | Model metadata as JSON (`{"ok":true,"info":{…}}`) |
| `POST` | `/convert` | Converted self-contained `.glb` (`model/gltf-binary`) |
| `GET` | `/presets` | Installed scene presets, lighting, motions, styles, materials, and output formats |
| `GET` | `/openapi.json` | OpenAPI 3.0.3 description of the API |
| `GET` | `/`, `/health`, `/healthz`, `/readyz` | `{"status":"ok","version":"…","adapter":"…","device":"…"}` |
| `GET` | `/info` | Version, adapter, device, and `max_upload_bytes` |

## Render

Upload the model file as the raw request body (or as `multipart/form-data` with a file field), and pass render options as query parameters:

```sh
curl --data-binary @chair.glb \
  "http://localhost:8080/render?preset=gallery&size=512&format=webp" -o chair.webp
```

Multi-file assets, such as `.gltf` + `.bin` + textures, `.obj` + `.mtl` + textures, or a texture folder for material previews, can be uploaded as a `.zip` archive.

The server detects binary formats automatically from file headers. For text formats such as `.obj` or `.usda`, include `?filename=chair.obj` or an `X-Filename` header.

Supported query parameters (default output is a 512 × 512 WebP):

- **Output:** `size`, `format` (`webp`, `png`, `jpg`, `jpeg`, `gif`, `rgba`), `quality`, `webp_quality`, `jpeg_quality`, `fps`
- **Look:** `preset`, `lighting`, `style`, `environment` (bundled or procedural name), `env_rotation`, `env_intensity`, `floor`, `floor_reflection`, `shadow_opacity`, `shadow_softness`, `backdrop`, `backdrop_colors` (`#RRGGBB,#RRGGBB` or `RRGGBB,RRGGBB`), `background` (`#RRGGBB` or `#RRGGBBAA`), `transparent`
- **Post-processing:** `tone_mapper`, `exposure`, `contrast`, `saturation`, `msaa`, `ssao`, `bloom`, `vignette`, `dof`
- **Camera & transform:** `view`, `projection`, `azimuth`, `elevation`, `zoom`, `padding`, `fov`, `object_rotation`
- **Sheets:** `contact_sheet=1` (with optional `views=front,right,top`, up to 16 views), `inspect_sheet=1`, `ortho_sheet=1`
- **Animation & motion:** `motion` (`turntable`, `spin`, `orbit-grid`, `showcase`, `pendulum`, `crane`, `push-in`, `reveal`, `explode`), `elevations` (comma-separated for `orbit-grid`, up to 16), `frames` (1–120; returns animated WebP or GIF when >1), `clip`, `clip_index`, `time`, `start_time`, `end_time`
- **Model selection:** `scene`, `variant`, `variant_index`, `node` (comma-separated names or indices), `explode`, `explode_mode`
- **Material previews:** `material` (`sphere`, `table`, `drape`, `folds`), `material_index`, `tiles`, `displacement`

Every `/render` response includes timing and adapter headers:

| Header | Value |
| --- | --- |
| `X-Frame3D-Elapsed-Ms` | Render duration in milliseconds |
| `X-Frame3D-Device` | `gpu` or `cpu` |
| `X-Frame3D-Adapter` | Active GPU or CPU driver name |

## Inspect and convert

```sh
curl --data-binary @chair.glb "http://localhost:8080/inspect?fast=1"
curl --data-binary @part.fbx "http://localhost:8080/convert?filename=part.fbx" -o part.glb
```

`/inspect` accepts `?fast=1` for header-first inspection and returns `{"ok": true, "info": {…}}`. `/convert` converts any supported format or `.zip` bundle into a self-contained binary `.glb`.

## Errors

Errors return JSON (`{"error": "…"}`) with standard HTTP status codes:

- `400`: invalid query parameters, empty payload, or render pixel budget exceeded
- `413`: upload exceeds `--max-upload-mb`
- `422`: model could not be parsed or rendered
- `503`: server busy (connection cap or concurrent render memory budget reached)

## Configuration

Configure `frame3d serve` with CLI flags or environment variables:

| Flag | Environment variable | Default | Meaning |
| --- | --- | --- | --- |
| `--host` | `FRAME3D_HOST` | `0.0.0.0` | IPv4 bind address |
| `-p, --port` | `FRAME3D_PORT` | `8080` | TCP listen port |
| `--device` | `FRAME3D_DEVICE` | `auto` | `auto`, `gpu`, or `cpu` |
| `--max-upload-mb` | `FRAME3D_MAX_UPLOAD_MB` | `128` | Maximum upload size in MB (1–2048) |
| `--cache-mb` | `FRAME3D_CACHE_MB` | `64` | In-memory asset LRU cache budget in MB (`0` disables caching, up to 2048) |
| `--max-render-mb` | `FRAME3D_MAX_RENDER_MB` | `256` | Maximum concurrent RGBA pixel buffer budget in MB (1–4096) |
| `--max-texture-size` | `FRAME3D_MAX_TEXTURE_SIZE` | `0` | Cap decoded texture edge in pixels (`0` = adapter default) |
| `--cors` | `FRAME3D_CORS` | `*` | Value for `Access-Control-Allow-Origin` (empty to disable) |

## Deployment notes

`frame3d serve` does not implement authentication or TLS. Place it behind a reverse proxy or on a private network. Each instance is stateless and holds one dedicated renderer thread, so scale horizontally by running one container or process per CPU group or GPU.
