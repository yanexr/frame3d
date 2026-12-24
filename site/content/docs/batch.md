---
title: Batch processing
seo: Batch render 3D models with JSONL
description: Render, inspect, and convert hundreds or thousands of 3D models through a single persistent JSONL worker process.
---

Initializing a graphics context, loading shaders, and parsing a 3D model take time on each CLI invocation. `frame3d batch` initializes the renderer once, caches the most recently loaded model and prefiltered environments, and processes streaming JSONL jobs over stdin/stdout.

Use `batch` whenever you need more than a handful of renders.

```sh
frame3d batch < jobs.jsonl > results.jsonl
```

Each line on stdin is one JSON object; each completed job writes one flushed JSON line to stdout.

## Job format

```json
{"id":"meta","op":"inspect","input":"chair.glb","fast":true}
{"id":"glb","op":"convert","input":"chair.fbx","output":"chair.glb","force":true}
{"id":1,"input":"chair.glb","output":"front.webp","size":512,"preset":"gallery","azimuth":0}
{"id":2,"input":"chair.glb","output":"side.webp","size":512,"preset":"gallery","azimuth":90}
```

- `op` is `"render"` (default), `"inspect"`, or `"convert"`.
- `id` is optional and echoed back in the response so you can correlate results.
- `input` (or `model`) is the path to the 3D file or texture folder.
- Consecutive jobs on the same unchanged file reuse the loaded model in memory.

## Render fields

Render jobs accept the same options as `frame3d render`, using underscores instead of hyphens:

| Field | Type | Equivalent flag |
| --- | --- | --- |
| `output` / `output_dir` | string | `-o` / `--output-dir` |
| `size` | `512`, `"1920x1080"`, or `[1920, 1080]` | `--size` |
| `format`, `depth_format` | string | `--format`, `--depth-format` |
| `webp_quality`, `jpeg_quality`, `fps` | number | `--webp-quality`, `--jpeg-quality`, `--fps` |
| `material`, `material_index`, `tiles`, `height_map`, `displacement` | string / number | `--material` options |
| `preset`, `lighting`, `style` | string | `--preset`, `--lighting`, `--style` |
| `environment`, `env_rotation`, `env_intensity` | string / number | `--environment`, `--env-rotation`, `--env-intensity` |
| `background` | `"#rrggbb"` or `[r, g, b, a]` | `--background` |
| `floor`, `floor_reflection`, `floor_texture`, `shadow_opacity`, `shadow_softness` | string / number | floor and shadow flags |
| `backdrop`, `backdrop_colors` | string / 2-element array | `--backdrop`, `--backdrop-colors` |
| `tone_mapper`, `exposure`, `msaa` | string / number | post-processing flags |
| `ssao`, `bloom`, `vignette`, `dof` | boolean | `--ssao`, `--bloom`, `--vignette`, `--dof` |
| `azimuth`, `elevation`, `zoom`, `padding`, `fov`, `projection` | number / string | orbit camera flags |
| `view` / `views` | string / string array | `--view` |
| `camera` | `{"position":[x,y,z],"target":[x,y,z],"up":…,"fov":…}` | `--camera-pos` options |
| `object_rotation` | `[x, y, z]` | `--object-rotation` |
| `motion`, `frames`, `elevations` | string / number / array | `--motion`, `--frames`, `--elevations` |
| `contact_sheet`, `inspect_sheet`, `ortho_sheet`, `data_pack` | boolean | sheet and data pack flags |
| `clip`, `clip_index`, `time`, `start_time`, `end_time`, `scene` | string / number | animation and scene flags |
| `variant`, `variant_index`, `nodes` | string / number / array | variant and node flags |
| `explode`, `explode_mode` | number / string | `--explode`, `--explode-mode` |
| `transparent`, `force` | boolean | `--transparent`, `--force` |

## Responses

```json
{"id":1,"ok":true,"outputs":["front.webp"],"shots":1,"adapter":"AMD Radeon RX 580 Series","device":"gpu","elapsed_ms":10.9}
{"id":"meta","ok":true,"info":{"format":"glb","stats":{"triangle_count":6148}},"elapsed_ms":0.4}
{"id":3,"ok":false,"error":"unknown style 'chalk'; choose pbr, clay, …","elapsed_ms":0.1}
```

A failed job emits `"ok": false` with an `error` message and continues processing subsequent lines. The process exits with `1` at the end if any job failed. Pass `--fail-fast` to exit immediately on the first error.

## CLI options

```sh
frame3d batch --device auto --max-texture-size 2048
```

| Flag | Meaning |
| --- | --- |
| `--device` | `auto` (default), `gpu`, or `cpu` |
| `--max-texture-size` | Cap decoded texture resolution in pixels (`0` = adapter default) |
| `--fail-fast` | Stop immediately on the first failed job |

## Calling batch mode from a script

Any language that can spawn a subprocess and read line-delimited JSON can drive `frame3d batch` directly. The [Node.js SDK](/docs/node/) wraps a pool of batch workers. Example in Python:

```python
import json, subprocess

proc = subprocess.Popen(
    ["frame3d", "batch"],
    stdin=subprocess.PIPE,
    stdout=subprocess.PIPE,
    text=True,
)

def render(job):
    proc.stdin.write(json.dumps(job) + "\n")
    proc.stdin.flush()
    return json.loads(proc.stdout.readline())

for az in range(0, 360, 45):
    print(render({"input": "chair.glb", "output": f"chair-{az}.webp", "azimuth": az, "size": 512}))
```

To scale across multiple CPU cores or GPUs, run multiple `frame3d batch` workers in parallel.
