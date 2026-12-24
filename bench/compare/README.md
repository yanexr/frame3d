# Reproducible Comparison Benchmarks

Compares **Frame3D** against **F3D**, **Three.js + Headless Chrome/Chromium**, and **Blender EEVEE** on identical public 3D models (`DamagedHelmet.glb`, `ToyCar.glb`, `AntiqueCamera.glb`, and a deterministically generated 524K-triangle `torus-524k.glb`).

## Methodology

- **Output:** `512×512` transparent RGBA PNG, PBR lighting (IBL + directional key/rim), anti-aliasing, and tone mapping.
- **Hardware GPU suite (`run_benchmark.py`):** Native Windows GPU comparison — median of 5 cold single-shot CLI runs + 24 warm frames in a single session (`frame3d batch`, F3D `libf3d`, Three.js page reuse, Blender Python loop). Saves side-by-side PNG renders in `results/renders/`.
- **CPU-only Docker suite (`run_cpu_docker_benchmark.py`):** All containers capped identically to `--cpus=4` — compares Docker image size (uncompressed & gzipped) and warm 12-frame throughput across Frame3D (`llvmpipe` and `SwiftShader`), F3D (`llvmpipe`), and Three.js + Headless Chromium (`SwiftShader`).

## Run Locally

```sh
# 1. Hardware GPU benchmark
python bench/compare/run_benchmark.py --prepare
python bench/compare/run_benchmark.py --run

# 2. CPU-only Docker server benchmark (--cpus=4)
docker build -f bench/compare/docker/Dockerfile.f3d -t bench-f3d-cpu bench/compare
docker build -f bench/compare/docker/Dockerfile.threejs -t bench-threejs-cpu bench/compare
python bench/compare/run_cpu_docker_benchmark.py
```

Downloaded models (`assets/`) and benchmark outputs (`results/`) are gitignored.
