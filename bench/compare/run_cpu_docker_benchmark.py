#!/usr/bin/env python3
"""
Apples-to-apples CPU-only Docker server benchmark (all containers capped to --cpus=4).

Compares:
  1. Frame3D (llvmpipe)        — frame3d:cpu
  2. Frame3D (SwiftShader)     — frame3d:cpu-swiftshader
  3. F3D 4.0.1 (libf3d CPU)    — bench-f3d-cpu (Mesa llvmpipe)
  4. Three.js + Chromium (CPU) — bench-threejs-cpu (SwiftShader WebGL)

Measures Docker image size (uncompressed & gzipped), cold single-shot, and warm 24-frame
512x512 transparent RGBA PNG throughput.
"""

from __future__ import annotations

import json
import statistics
import subprocess
import tempfile
import time
import zlib
from pathlib import Path

from fetch_assets import ensure_assets

HERE = Path(__file__).resolve().parent
RESULTS_DIR = HERE / "results"
MODELS = ["DamagedHelmet.glb", "ToyCar.glb", "AntiqueCamera.glb", "torus-524k.glb"]
CPUS = "4"


def parse_bench_json(stdout: str) -> dict:
    for line in stdout.splitlines():
        if line.startswith("BENCH_JSON:"):
            return json.loads(line[len("BENCH_JSON:") :])
    raise RuntimeError(f"Missing BENCH_JSON:\n{stdout[-800:]}")


def image_sizes(image: str) -> dict:
    raw_sz = subprocess.check_output(["docker", "images", image, "--format", "{{.Size}}"], text=True).strip()
    p = subprocess.Popen(["docker", "save", image], stdout=subprocess.PIPE)
    co = zlib.compressobj(level=6, wbits=31)
    gz_bytes = 0
    assert p.stdout is not None
    while True:
        chunk = p.stdout.read(1 << 20)
        if not chunk:
            break
        gz_bytes += len(co.compress(chunk))
    gz_bytes += len(co.flush())
    p.wait()
    return {"uncompressed": raw_sz, "gzipped_mb": round(gz_bytes / (1024 * 1024), 1)}


def bench_frame3d_docker(image: str, model: Path, size: int, frames: int) -> dict:
    with tempfile.TemporaryDirectory(prefix="cpu-f3d-") as td:
        td_p = Path(td)
        # Cold
        t0 = time.perf_counter()
        subprocess.run(
            [
                "docker", "run", "--rm", f"--cpus={CPUS}",
                "-v", f"{model.parent}:/models:ro",
                "-v", f"{td_p}:/out",
                image,
                "render", f"/models/{model.name}",
                "--preset", "product", "--transparent",
                "--size", str(size), "-o", "/out/cold.png", "--force",
            ],
            check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
        )
        cold_ms = (time.perf_counter() - t0) * 1000.0

        # Warm batch
        jobs = [
            {
                "id": i,
                "op": "render",
                "input": f"/models/{model.name}",
                "output": f"/out/w_{i:03d}.png",
                "size": size,
                "preset": "product",
                "transparent": True,
                "azimuth": 35.0 + (360.0 * i / frames),
                "elevation": 18.0,
                "force": True,
            }
            for i in range(frames)
        ]
        payload = "\n".join(json.dumps(j) for j in jobs) + "\n"
        t1 = time.perf_counter()
        proc = subprocess.run(
            [
                "docker", "run", "--rm", "-i", f"--cpus={CPUS}",
                "-v", f"{model.parent}:/models:ro",
                "-v", f"{td_p}:/out",
                image,
                "batch", "--device", "cpu",
            ],
            input=payload, text=True, capture_output=True, check=True,
        )
        total_ms = (time.perf_counter() - t1) * 1000.0
        lines = [json.loads(ln) for ln in proc.stdout.strip().splitlines() if ln.strip()]
        per_frame = [x["elapsed_ms"] for x in lines]
        steady = per_frame[1:] if len(per_frame) > 1 else per_frame
        med = statistics.median(steady)
        return {
            "cold_ms": round(cold_ms, 1),
            "warm_median_ms": round(med, 2),
            "warm_fps": round(1000.0 / med, 1),
            "total_batch_ms": round(total_ms, 1),
        }


def bench_f3d_docker(model: Path, size: int, frames: int) -> dict:
    hdri = HERE.parents[1] / "environments" / "photo-studio.jpg"
    hdri_mount = ["-v", f"{hdri}:/bench/hdri.jpg:ro"] if hdri.is_file() else []
    hdri_args = ["--hdri", "/bench/hdri.jpg"] if hdri.is_file() else []
    with tempfile.TemporaryDirectory(prefix="cpu-vtk-") as td:
        td_p = Path(td)
        # Cold (1 frame)
        t0 = time.perf_counter()
        subprocess.run(
            [
                "docker", "run", "--rm", f"--cpus={CPUS}",
                "-v", f"{model.parent}:/models:ro",
                "-v", f"{td_p}:/out",
                *hdri_mount,
                "bench-f3d-cpu",
                "--model", f"/models/{model.name}",
                "--out-dir", "/out",
                "--size", str(size),
                "--frames", "1",
                "--prefix", "cold",
                *hdri_args,
            ],
            check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
        )
        cold_ms = (time.perf_counter() - t0) * 1000.0

        # Warm (N frames)
        t1 = time.perf_counter()
        proc = subprocess.run(
            [
                "docker", "run", "--rm", f"--cpus={CPUS}",
                "-v", f"{model.parent}:/models:ro",
                "-v", f"{td_p}:/out",
                *hdri_mount,
                "bench-f3d-cpu",
                "--model", f"/models/{model.name}",
                "--out-dir", "/out",
                "--size", str(size),
                "--frames", str(frames),
                "--prefix", "warm",
                *hdri_args,
            ],
            capture_output=True, text=True, check=True,
        )
        total_ms = (time.perf_counter() - t1) * 1000.0
        data = parse_bench_json(proc.stdout)
        ft = data["frame_times_ms"]
        steady = ft[1:] if len(ft) > 1 else ft
        med = statistics.median(steady)
        return {
            "cold_ms": round(cold_ms, 1),
            "warm_median_ms": round(med, 2),
            "warm_fps": round(1000.0 / med, 1),
            "total_batch_ms": round(total_ms, 1),
        }


def bench_threejs_docker(model: Path, size: int, frames: int) -> dict:
    with tempfile.TemporaryDirectory(prefix="cpu-three-") as td:
        td_p = Path(td)
        # Cold (1 frame)
        t0 = time.perf_counter()
        subprocess.run(
            [
                "docker", "run", "--rm", f"--cpus={CPUS}",
                "-v", f"{model.parent}:/models:ro",
                "-v", f"{td_p}:/out",
                "bench-threejs-cpu",
                "--tools-dir", "/bench",
                "--model", f"/models/{model.name}",
                "--out-dir", "/out",
                "--size", str(size),
                "--frames", "1",
                "--prefix", "cold",
                "--cpu", "1",
            ],
            check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
        )
        cold_ms = (time.perf_counter() - t0) * 1000.0

        # Warm (N frames)
        t1 = time.perf_counter()
        proc = subprocess.run(
            [
                "docker", "run", "--rm", f"--cpus={CPUS}",
                "-v", f"{model.parent}:/models:ro",
                "-v", f"{td_p}:/out",
                "bench-threejs-cpu",
                "--tools-dir", "/bench",
                "--model", f"/models/{model.name}",
                "--out-dir", "/out",
                "--size", str(size),
                "--frames", str(frames),
                "--prefix", "warm",
                "--cpu", "1",
            ],
            capture_output=True, text=True, check=True,
        )
        total_ms = (time.perf_counter() - t1) * 1000.0
        data = parse_bench_json(proc.stdout)
        ft = data["frame_times_ms"]
        steady = ft[1:] if len(ft) > 1 else ft
        med = statistics.median(steady)
        return {
            "cold_ms": round(cold_ms, 1),
            "warm_median_ms": round(med, 2),
            "warm_fps": round(1000.0 / med, 1),
            "total_batch_ms": round(total_ms, 1),
        }


def main() -> int:
    assets = ensure_assets()
    RESULTS_DIR.mkdir(parents=True, exist_ok=True)
    size = 512
    frames = 12  # 12 warm frames per CPU container keeps total runtime ~2 minutes

    print("=== Measuring Docker Image Sizes ===", flush=True)
    images = {
        "frame3d_cpu_llvmpipe": image_sizes("frame3d:cpu"),
        "frame3d_cpu_swiftshader": image_sizes("frame3d:cpu-swiftshader"),
        "f3d_cpu_llvmpipe": image_sizes("bench-f3d-cpu"),
        "threejs_chromium_cpu": image_sizes("bench-threejs-cpu"),
    }
    for k, v in images.items():
        print(f"  {k:26s}: {v['uncompressed']:8s} uncompressed | {v['gzipped_mb']:6.1f} MB gzipped", flush=True)

    out = {
        "timestamp": time.strftime("%Y-%m-%dT%H:%M:%S"),
        "cpu_limit": f"--cpus={CPUS} (AMD Ryzen 5 3600 host, Docker Desktop WSL2)",
        "settings": {"resolution": f"{size}x{size}", "format": "PNG (RGBA transparent)", "warm_frames": frames},
        "images": images,
        "models": {},
    }

    for model_name in MODELS:
        model = assets[model_name]
        print(f"\n=== CPU Docker (--cpus={CPUS}) :: {model_name} ===", flush=True)
        entry: dict = {}

        r = bench_frame3d_docker("frame3d:cpu", model, size, frames)
        entry["frame3d_cpu_llvmpipe"] = r
        print(f"  Frame3D (llvmpipe)     | cold={r['cold_ms']:7.1f} ms | warm={r['warm_median_ms']:6.1f} ms ({r['warm_fps']} FPS)", flush=True)

        try:
            rs = bench_frame3d_docker("frame3d:cpu-swiftshader", model, size, frames)
            entry["frame3d_cpu_swiftshader"] = rs
            print(f"  Frame3D (SwiftShader)  | cold={rs['cold_ms']:7.1f} ms | warm={rs['warm_median_ms']:6.1f} ms ({rs['warm_fps']} FPS)", flush=True)
        except Exception as exc:
            print(f"  Frame3D (SwiftShader)  | skipped ({exc})", flush=True)

        try:
            rf = bench_f3d_docker(model, size, frames)
            entry["f3d_cpu_llvmpipe"] = rf
            print(f"  F3D 4.0 (llvmpipe)     | cold={rf['cold_ms']:7.1f} ms | warm={rf['warm_median_ms']:6.1f} ms ({rf['warm_fps']} FPS)", flush=True)
        except Exception as exc:
            print(f"  F3D 4.0 (llvmpipe)     | failed ({exc})", flush=True)

        try:
            rt = bench_threejs_docker(model, size, frames)
            entry["threejs_chromium_cpu"] = rt
            print(f"  Three.js + Chromium    | cold={rt['cold_ms']:7.1f} ms | warm={rt['warm_median_ms']:6.1f} ms ({rt['warm_fps']} FPS)", flush=True)
        except Exception as exc:
            print(f"  Three.js + Chromium    | failed ({exc})", flush=True)

        out["models"][model_name] = entry

    (RESULTS_DIR / "cpu_docker_summary.json").write_text(json.dumps(out, indent=2) + "\n")
    print("\nWrote:", RESULTS_DIR / "cpu_docker_summary.json")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
