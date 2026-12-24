#!/usr/bin/env python3
"""
Fair, reproducible benchmark suite comparing Frame3D against F3D, Blender EEVEE,
and Three.js + Headless Chrome.

Usage:
  python bench/compare/run_benchmark.py --prepare   # Download assets & tools, verify 1-frame dry run
  python bench/compare/run_benchmark.py --run       # Execute clean timed benchmark (keep PC idle!)
"""

from __future__ import annotations

import argparse
import json
import os
import platform
import shutil
import statistics
import subprocess
import sys
import tempfile
import time
import urllib.request
import zipfile
from pathlib import Path

from fetch_assets import ensure_assets

HERE = Path(__file__).resolve().parent
RESULTS_DIR = HERE / "results"
RENDERS_DIR = RESULTS_DIR / "renders"

# External tool cache outside git repo
WIN_TOOLS = Path(r"C:\Users\yanni\.cache\frame3d-win\bench-tools")
F3D_WIN_URL = "https://github.com/f3d-app/f3d/releases/download/v4.0.1/F3D-4.0.1-Windows-x86_64.zip"

_DEFAULT_BUILD_BIN = Path(r"C:\Users\yanni\.cache\frame3d-win\build-frame3d\frame3d.exe")
_DEFAULT_INSTALLED_BIN = Path(os.environ.get("LOCALAPPDATA", "")) / "Frame3D" / "frame3d.exe"
FRAME3D_BIN = Path(os.environ.get("FRAME3D_BIN", _DEFAULT_BUILD_BIN if _DEFAULT_BUILD_BIN.exists() else _DEFAULT_INSTALLED_BIN))
BLENDER_BIN = Path(r"C:\Program Files\Blender Foundation\Blender 5.3\blender.exe")
CHROME_BIN = Path(r"C:\Program Files\Google\Chrome\Application\chrome.exe")


def find_studio_hdri() -> Path | None:
    bl_studio = BLENDER_BIN.parent / "5.3" / "datafiles" / "studiolights" / "world" / "studio.exr"
    if bl_studio.is_file():
        return bl_studio
    repo_jpg = HERE.parents[1] / "environments" / "photo-studio.jpg"
    return repo_jpg if repo_jpg.is_file() else None

MODELS = ["DamagedHelmet.glb", "ToyCar.glb", "AntiqueCamera.glb", "torus-524k.glb"]


def find_f3d_bin() -> Path | None:
    f3d_root = WIN_TOOLS / "f3d"
    for p in f3d_root.rglob("f3d.exe"):
        return p
    return None


def prepare_tools() -> None:
    WIN_TOOLS.mkdir(parents=True, exist_ok=True)
    # 1. Portable F3D 4.0.1 Windows
    if not find_f3d_bin():
        zpath = WIN_TOOLS / "f3d-4.0.1-win64.zip"
        if not zpath.exists():
            print("Downloading F3D v4.0.1 Windows x64 (65 MB)...", flush=True)
            tmp = zpath.with_suffix(".part")
            urllib.request.urlretrieve(F3D_WIN_URL, tmp)
            tmp.replace(zpath)
        print("Extracting F3D v4.0.1...", flush=True)
        with zipfile.ZipFile(zpath) as zf:
            zf.extractall(WIN_TOOLS / "f3d")
    print("F3D ready:", find_f3d_bin())

    # 1b. F3D 4.0.1 Python wheel (for fair warm in-process libf3d comparison)
    f3d_py = WIN_TOOLS / "f3d-py"
    if not (f3d_py / "f3d").exists():
        print("Installing f3d==4.0.1 Python package into cache...", flush=True)
        subprocess.run([sys.executable, "-m", "pip", "install", "--quiet", "--target", str(f3d_py), "f3d==4.0.1"], check=True)
    print("F3D Python (libf3d) ready:", f3d_py)

    # 2. Three.js + playwright-core (uses existing Chrome; no 200 MB browser download)
    tdir = WIN_TOOLS / "threejs"
    tdir.mkdir(parents=True, exist_ok=True)
    if not (tdir / "node_modules" / "three").exists() or not (tdir / "node_modules" / "playwright-core").exists():
        pkg = tdir / "package.json"
        if not pkg.exists():
            pkg.write_text('{"name":"frame3d-bench-threejs","private":true}\n')
        print("Installing three + playwright-core into cache...", flush=True)
        npm = shutil.which("npm.cmd") or shutil.which("npm")
        subprocess.run([npm, "install", "--no-audit", "--no-fund", "three", "playwright-core"], cwd=str(tdir), check=True)
    print("Three.js + playwright-core ready:", tdir)
    print("Blender ready:", BLENDER_BIN if BLENDER_BIN.exists() else "NOT FOUND")
    print("Chrome ready:", CHROME_BIN if CHROME_BIN.exists() else "NOT FOUND")
    print("Frame3D ready:", FRAME3D_BIN if FRAME3D_BIN.exists() else "NOT FOUND")


def parse_bench_json(stdout: str) -> dict:
    for line in stdout.splitlines():
        if line.startswith("BENCH_JSON:"):
            return json.loads(line[len("BENCH_JSON:") :])
    raise RuntimeError(f"Missing BENCH_JSON in output:\n{stdout[-800:]}")


# --- Runners ---

def run_frame3d_cold(model: Path, out_png: Path, size: int) -> float:
    if out_png.exists():
        out_png.unlink()
    t0 = time.perf_counter()
    subprocess.run(
        [
            str(FRAME3D_BIN), "render", str(model),
            "--preset", "product", "--transparent",
            "--size", str(size), "-o", str(out_png), "--force",
        ],
        check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
    )
    return (time.perf_counter() - t0) * 1000.0


def run_frame3d_warm(model: Path, out_dir: Path, size: int, frames: int) -> dict:
    jobs = [
        {
            "id": i,
            "op": "render",
            "input": str(model),
            "output": str(out_dir / f"f3d_{i:03d}.png"),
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
    t0 = time.perf_counter()
    proc = subprocess.run(
        [str(FRAME3D_BIN), "batch", "--device", "gpu"],
        input=payload, text=True, capture_output=True, check=True,
    )
    total_ms = (time.perf_counter() - t0) * 1000.0
    lines = [json.loads(ln) for ln in proc.stdout.strip().splitlines() if ln.strip()]
    assert len(lines) == frames and all(x.get("ok") for x in lines), proc.stderr
    per_frame = [x["elapsed_ms"] for x in lines]
    steady = per_frame[1:] if len(per_frame) > 1 else per_frame
    return {
        "first_ms": round(per_frame[0], 2),
        "warm_median_ms": round(statistics.median(steady), 2),
        "warm_fps": round(1000.0 / statistics.median(steady), 1),
        "total_ms": round(total_ms, 2),
    }


def run_f3d_cold(f3d_bin: Path, model: Path, out_png: Path, size: int) -> float:
    if out_png.exists():
        out_png.unlink()
    cmd = [
        str(f3d_bin), str(model),
        "--no-config",
        "--output", str(out_png),
        "--resolution", f"{size},{size}",
        "--hdri-ambient",
        "--anti-aliasing",
        "--tone-mapping",
        "--ambient-occlusion",
        "--no-background",
        "--camera-azimuth-angle=35",
        "--camera-elevation-angle=18",
        "--verbose=quiet",
    ]
    hdri = find_studio_hdri()
    if hdri:
        cmd.append(f"--hdri-file={hdri}")
    t0 = time.perf_counter()
    subprocess.run(cmd, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    return (time.perf_counter() - t0) * 1000.0


def run_f3d_warm_python(f3d_bin: Path, model: Path, out_dir: Path, size: int, frames: int) -> dict:
    """Measure fair warm in-process F3D v4.0.1 (libf3d) throughput."""
    cmd = [
        sys.executable, str(HERE / "f3d_warm_bench.py"),
        "--f3d-py-dir", str(WIN_TOOLS / "f3d-py"),
        "--model", str(model),
        "--out-dir", str(out_dir),
        "--size", str(size),
        "--frames", str(frames),
        "--prefix", "f3d_vtk",
    ]
    hdri = find_studio_hdri()
    if hdri:
        cmd.extend(["--hdri", str(hdri)])
    t0 = time.perf_counter()
    proc = subprocess.run(cmd, capture_output=True, text=True, check=True)
    total_ms = (time.perf_counter() - t0) * 1000.0
    data = parse_bench_json(proc.stdout)
    ft = data["frame_times_ms"]
    steady = ft[1:] if len(ft) > 1 else ft
    med = statistics.median(steady)
    return {
        "first_ms": round(ft[0], 2),
        "warm_median_ms": round(med, 2),
        "warm_fps": round(1000.0 / med, 1),
        "total_ms": round(total_ms, 2),
    }


def run_blender(model: Path, out_dir: Path, size: int, frames: int, prefix: str) -> tuple[float, dict]:
    t0 = time.perf_counter()
    proc = subprocess.run(
        [
            str(BLENDER_BIN), "--background", "--factory-startup",
            "--python", str(HERE / "blender_bench.py"),
            "--",
            "--model", str(model),
            "--out-dir", str(out_dir),
            "--size", str(size),
            "--frames", str(frames),
            "--prefix", prefix,
        ],
        capture_output=True, text=True, check=True,
    )
    wall_ms = (time.perf_counter() - t0) * 1000.0
    data = parse_bench_json(proc.stdout)
    return wall_ms, data


def run_threejs(model: Path, out_dir: Path, size: int, frames: int, prefix: str) -> tuple[float, dict]:
    t0 = time.perf_counter()
    proc = subprocess.run(
        [
            "node", str(HERE / "threejs_bench.mjs"),
            "--tools-dir", str(WIN_TOOLS / "threejs"),
            "--model", str(model),
            "--out-dir", str(out_dir),
            "--size", str(size),
            "--frames", str(frames),
            "--prefix", prefix,
            "--chrome", str(CHROME_BIN),
        ],
        capture_output=True, text=True, check=True,
    )
    wall_ms = (time.perf_counter() - t0) * 1000.0
    data = parse_bench_json(proc.stdout)
    return wall_ms, data


def dry_run(assets: dict[str, Path]) -> None:
    f3d_bin = find_f3d_bin()
    model = assets["DamagedHelmet.glb"]
    with tempfile.TemporaryDirectory(prefix="f3d-dry-") as td:
        td_p = Path(td)
        print("\n=== DRY RUN (1 frame of DamagedHelmet.glb @ 512x512 per tool) ===", flush=True)
        ms = run_frame3d_cold(model, td_p / "frame3d.png", 512)
        print(f"  [OK] Frame3D (RX 580)          : {ms:7.1f} ms ({(td_p / 'frame3d.png').stat().st_size:,} bytes)", flush=True)

        ms = run_f3d_cold(f3d_bin, model, td_p / "f3d.png", 512)
        print(f"  [OK] F3D v4.0.1 (RX 580)       : {ms:7.1f} ms ({(td_p / 'f3d.png').stat().st_size:,} bytes)", flush=True)

        w, d = run_blender(model, td_p, 512, 1, "blender")
        print(f"  [OK] Blender 5.3 EEVEE (RX 580): {w:7.1f} ms ({(td_p / 'blender_000.png').stat().st_size:,} bytes, engine={d['engine']})", flush=True)

        w, d = run_threejs(model, td_p, 512, 1, "threejs")
        print(f"  [OK] Three.js + Chrome (RX 580): {w:7.1f} ms ({(td_p / 'threejs_000.png').stat().st_size:,} bytes)", flush=True)
    print("\nALL_TOOLS_VERIFIED_READY")


def collect_environment_metadata(f3d_bin: Path | None) -> dict:
    meta: dict = {
        "os": platform.platform(),
        "cpu_model": platform.processor(),
        "cpu_threads": os.cpu_count(),
        "ram_gb": None,
        "gpu": None,
        "tool_versions": {},
    }
    if sys.platform == "win32":
        try:
            ps = (
                "$c = Get-CimInstance Win32_Processor; "
                "$g = (Get-CimInstance Win32_VideoController | Select-Object -First 1).Name; "
                "$r = [math]::Round((Get-CimInstance Win32_ComputerSystem).TotalPhysicalMemory/1GB, 1); "
                "ConvertTo-Json @{cpu=$c.Name.Trim(); cores=$c.NumberOfCores; threads=$c.NumberOfLogicalProcessors; ram_gb=$r; gpu=$g}"
            )
            info = json.loads(subprocess.check_output(["powershell", "-NoProfile", "-Command", ps], text=True))
            meta["cpu_model"] = info.get("cpu")
            meta["cpu_cores"] = info.get("cores")
            meta["cpu_threads"] = info.get("threads")
            meta["ram_gb"] = info.get("ram_gb")
            meta["gpu"] = info.get("gpu")
        except Exception:
            pass
        try:
            chrome_v = subprocess.check_output(
                ["powershell", "-NoProfile", "-Command", f"(Get-Item '{CHROME_BIN}').VersionInfo.ProductVersion"],
                text=True,
            ).strip()
            meta["tool_versions"]["chrome"] = chrome_v
        except Exception:
            pass
    try:
        meta["tool_versions"]["frame3d"] = subprocess.check_output([str(FRAME3D_BIN), "--version"], text=True).strip()
        meta["tool_versions"]["filament"] = "1.81.1"
    except Exception:
        pass
    try:
        bl = subprocess.check_output([str(BLENDER_BIN), "--version"], text=True).splitlines()[0].strip()
        meta["tool_versions"]["blender"] = bl
    except Exception:
        pass
    try:
        f3d_v = subprocess.check_output(
            [sys.executable, "-c", f"import sys; sys.path.insert(0, r'{WIN_TOOLS / 'f3d-py'}'); import f3d; print(f3d.Engine.get_lib_info().version)"],
            text=True,
        ).strip()
        meta["tool_versions"]["f3d"] = f3d_v
    except Exception:
        pass
    for pkg_name in ("three", "playwright-core"):
        pkg_json = WIN_TOOLS / "threejs" / "node_modules" / pkg_name / "package.json"
        if pkg_json.exists():
            meta["tool_versions"][pkg_name] = json.loads(pkg_json.read_text()).get("version")
    try:
        meta["tool_versions"]["node"] = subprocess.check_output(["node", "--version"], text=True).strip()
    except Exception:
        pass
    meta["tool_versions"]["docker_cpu_driver"] = "Mesa llvmpipe 25.0.7 (LP_NUM_THREADS=4)"
    return meta


def full_run(assets: dict[str, Path], size: int, cold_runs: int, warm_frames: int) -> None:
    f3d_bin = find_f3d_bin()
    RESULTS_DIR.mkdir(parents=True, exist_ok=True)
    RENDERS_DIR.mkdir(parents=True, exist_ok=True)

    env_meta = collect_environment_metadata(f3d_bin)
    summary = {
        "timestamp": time.strftime("%Y-%m-%dT%H:%M:%S"),
        "environment": env_meta,
        "settings": {
            "resolution": f"{size}x{size}",
            "format": "PNG (RGBA transparent)",
            "cold_runs": cold_runs,
            "warm_frames": warm_frames,
        },
        "models": {},
    }

    for model_name in MODELS:
        model = assets[model_name]
        stem = model.stem
        print(f"\n================ {model_name} ({model.stat().st_size / 1e6:.2f} MB) ================", flush=True)
        entry = {"file_mb": round(model.stat().st_size / 1e6, 2), "tools": {}}

        with tempfile.TemporaryDirectory(prefix=f"bench-{stem}-") as td:
            td_p = Path(td)

            # 1. Frame3D v2 (Windows RX 580 GPU)
            cold = [run_frame3d_cold(model, td_p / f"f3d_c_{k}.png", size) for k in range(cold_runs)]
            shutil.copy2(td_p / "f3d_c_0.png", RENDERS_DIR / f"frame3d_{stem}.png")
            warm = run_frame3d_warm(model, td_p / "f3d_w" if (td_p / "f3d_w").mkdir(exist_ok=True) or True else td_p, size, warm_frames)
            entry["tools"]["frame3d_gpu"] = {
                "cold_median_ms": round(statistics.median(cold), 1),
                "cold_runs_ms": [round(x, 1) for x in cold],
                **warm,
            }
            print(f"  Frame3D (GPU)      | cold={statistics.median(cold):7.1f} ms | warm={warm['warm_median_ms']:6.2f} ms ({warm['warm_fps']} FPS)", flush=True)

            # 2. F3D v4.0.1 (Windows RX 580 GPU)
            cold = [run_f3d_cold(f3d_bin, model, td_p / f"vtk_c_{k}.png", size) for k in range(cold_runs)]
            shutil.copy2(td_p / "vtk_c_0.png", RENDERS_DIR / f"f3d_{stem}.png")
            warm_f3d = run_f3d_warm_python(f3d_bin, model, td_p, size, warm_frames)
            entry["tools"]["f3d_gpu"] = {
                "cold_median_ms": round(statistics.median(cold), 1),
                "cold_runs_ms": [round(x, 1) for x in cold],
                **warm_f3d,
            }
            print(f"  F3D v4.0.1 (GPU)   | cold={statistics.median(cold):7.1f} ms | warm={warm_f3d['warm_median_ms']:6.2f} ms ({warm_f3d['warm_fps']} FPS)", flush=True)

            # 3. Blender 5.3 EEVEE (Windows RX 580 GPU)
            b_cold_times = []
            b_rss = 0.0
            for k in range(cold_runs):
                w, d = run_blender(model, td_p, size, 1, f"bl_c_{k}")
                b_cold_times.append(w)
                b_rss = max(b_rss, d.get("peak_rss_mb", 0.0))
            shutil.copy2(td_p / "bl_c_0_000.png", RENDERS_DIR / f"blender_{stem}.png")
            w_all, d_warm = run_blender(model, td_p, size, warm_frames, "bl_w")
            steady_b = d_warm["frame_times_ms"][1:] if len(d_warm["frame_times_ms"]) > 1 else d_warm["frame_times_ms"]
            entry["tools"]["blender_eevee_gpu"] = {
                "cold_median_ms": round(statistics.median(b_cold_times), 1),
                "cold_runs_ms": [round(x, 1) for x in b_cold_times],
                "first_ms": d_warm["frame_times_ms"][0],
                "warm_median_ms": round(statistics.median(steady_b), 2),
                "warm_fps": round(1000.0 / statistics.median(steady_b), 1),
                "total_ms": round(w_all, 1),
                "peak_rss_mb": round(max(b_rss, d_warm.get("peak_rss_mb", 0.0)), 1),
            }
            print(f"  Blender 5.3 EEVEE  | cold={statistics.median(b_cold_times):7.1f} ms | warm={statistics.median(steady_b):6.2f} ms ({1000.0/statistics.median(steady_b):.1f} FPS)", flush=True)

            # 4. Three.js + Headless Chrome (Windows RX 580 GPU)
            t_cold_times = []
            for k in range(cold_runs):
                w, _ = run_threejs(model, td_p, size, 1, f"th_c_{k}")
                t_cold_times.append(w)
            shutil.copy2(td_p / "th_c_0_000.png", RENDERS_DIR / f"threejs_{stem}.png")
            w_all, d_warm = run_threejs(model, td_p, size, warm_frames, "th_w")
            steady_t = d_warm["frame_times_ms"][1:] if len(d_warm["frame_times_ms"]) > 1 else d_warm["frame_times_ms"]
            entry["tools"]["threejs_chrome_gpu"] = {
                "cold_median_ms": round(statistics.median(t_cold_times), 1),
                "cold_runs_ms": [round(x, 1) for x in t_cold_times],
                "first_ms": d_warm["frame_times_ms"][0],
                "warm_median_ms": round(statistics.median(steady_t), 2),
                "warm_fps": round(1000.0 / statistics.median(steady_t), 1),
                "total_ms": round(w_all, 1),
            }
            print(f"  Three.js + Chrome  | cold={statistics.median(t_cold_times):7.1f} ms | warm={statistics.median(steady_t):6.2f} ms ({1000.0/statistics.median(steady_t):.1f} FPS)", flush=True)

        summary["models"][model_name] = entry

    (RESULTS_DIR / "summary.json").write_text(json.dumps(summary, indent=2) + "\n")
    write_markdown_report(summary)
    print("\nWrote:", RESULTS_DIR / "summary.json", "and", RESULTS_DIR / "report.md")


def write_markdown_report(summary: dict) -> None:
    env = summary.get("environment", {})
    vers = env.get("tool_versions", {})
    ver_str = ", ".join(f"{k} `{v}`" for k, v in vers.items())
    lines = [
        "# Frame3D — Reproducible Benchmark Report",
        "",
        f"- **Date:** {summary['timestamp']}",
        f"- **CPU:** {env.get('cpu_model')} ({env.get('cpu_cores')} cores / {env.get('cpu_threads')} threads), {env.get('ram_gb')} GB RAM",
        f"- **GPU:** {env.get('gpu')}",
        f"- **Tool versions:** {ver_str}",
        f"- **Settings:** {summary['settings']['resolution']} {summary['settings']['format']}, "
        f"{summary['settings']['cold_runs']} cold runs (median), {summary['settings']['warm_frames']} warm frames",
        "",
        "## Cold Single-Shot — Hardware GPU (ms, lower is better)",
        "",
        "| Model | Frame3D | F3D | Three.js + Chrome | Blender EEVEE |",
        "| --- | ---: | ---: | ---: | ---: |",
    ]
    for m, entry in summary["models"].items():
        t = entry["tools"]
        lines.append(
            f"| `{m}` ({entry['file_mb']} MB) | **{t['frame3d_gpu']['cold_median_ms']:.0f} ms** | "
            f"{t['f3d_gpu']['cold_median_ms']:.0f} ms | {t['threejs_chrome_gpu']['cold_median_ms']:.0f} ms | "
            f"{t['blender_eevee_gpu']['cold_median_ms']:.0f} ms |"
        )
    lines += [
        "",
        "## Warm Throughput — Hardware GPU (ms/frame & renders/sec)",
        "",
        "| Model | Frame3D Batch | F3D libf3d | Three.js + Chrome | Blender EEVEE |",
        "| --- | ---: | ---: | ---: | ---: |",
    ]
    for m, entry in summary["models"].items():
        t = entry["tools"]
        f3d_w = t["frame3d_gpu"]
        th_w = t["threejs_chrome_gpu"]
        bl_w = t["blender_eevee_gpu"]
        vtk_w = t["f3d_gpu"]
        lines.append(
            f"| `{m}` | **{f3d_w['warm_median_ms']:.1f} ms ({f3d_w['warm_fps']} FPS)** | "
            f"{vtk_w['warm_median_ms']:.1f} ms ({vtk_w['warm_fps']} FPS) | "
            f"{th_w['warm_median_ms']:.1f} ms ({th_w['warm_fps']} FPS) | "
            f"{bl_w['warm_median_ms']:.1f} ms ({bl_w['warm_fps']} FPS) |"
        )
    lines += [
        "",
        "Side-by-side PNG renders are saved in `bench/compare/results/renders/`.",
    ]
    (RESULTS_DIR / "report.md").write_text("\n".join(lines) + "\n")


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--prepare", action="store_true", help="Download assets & tools and run 1-frame dry run")
    ap.add_argument("--run", action="store_true", help="Run full timed benchmark suite")
    ap.add_argument("--size", type=int, default=512)
    ap.add_argument("--cold-runs", type=int, default=5)
    ap.add_argument("--warm-frames", type=int, default=24)
    args = ap.parse_args()

    assets = ensure_assets()
    if args.prepare:
        prepare_tools()
        dry_run(assets)
        return 0
    if args.run:
        prepare_tools()
        full_run(assets, args.size, args.cold_runs, args.warm_frames)
        return 0
    ap.print_help()
    return 2


if __name__ == "__main__":
    raise SystemExit(main())
