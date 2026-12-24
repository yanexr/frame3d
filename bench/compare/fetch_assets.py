#!/usr/bin/env python3
"""Download pinned Khronos glTF-Sample-Assets and generate deterministic torus-524k.glb."""

from __future__ import annotations

import json
import math
import shutil
import struct
import urllib.request
from pathlib import Path

ASSETS_DIR = Path(__file__).resolve().parent / "assets"
LOCAL_CACHE = Path(__file__).resolve().parents[2] / "experiments" / ".lab" / "assets"

KHRONOS_MODELS = {
    "DamagedHelmet.glb": "https://raw.githubusercontent.com/KhronosGroup/glTF-Sample-Assets/main/Models/DamagedHelmet/glTF-Binary/DamagedHelmet.glb",
    "ToyCar.glb": "https://raw.githubusercontent.com/KhronosGroup/glTF-Sample-Assets/main/Models/ToyCar/glTF-Binary/ToyCar.glb",
    "AntiqueCamera.glb": "https://raw.githubusercontent.com/KhronosGroup/glTF-Sample-Assets/main/Models/AntiqueCamera/glTF-Binary/AntiqueCamera.glb",
}


def generate_torus_524k(out_path: Path, major_seg: int = 512, minor_seg: int = 512, force: bool = False) -> None:
    """Deterministically build a 524,288-triangle smooth PBR torus GLB (matches 512*512*2 tris)."""
    if not force and out_path.exists() and out_path.stat().st_size > 1_000_000:
        return
    print(f"Generating deterministic {major_seg * minor_seg * 2:,}-triangle {out_path.name}...", flush=True)
    R, r = 1.0, 0.38
    v_count = (major_seg + 1) * (minor_seg + 1)
    pos = bytearray(v_count * 12)
    nrm = bytearray(v_count * 12)
    pmin = [1e9, 1e9, 1e9]
    pmax = [-1e9, -1e9, -1e9]
    off = 0
    for i in range(major_seg + 1):
        u = (2.0 * math.pi * i) / major_seg
        cu, su = math.cos(u), math.sin(u)
        for j in range(minor_seg + 1):
            v = (2.0 * math.pi * j) / minor_seg
            cv, sv = math.cos(v), math.sin(v)
            nx, ny, nz = cu * cv, sv, su * cv
            px, py, pz = (R + r * cv) * cu, r * sv, (R + r * cv) * su
            struct.pack_into("<fff", pos, off, px, py, pz)
            struct.pack_into("<fff", nrm, off, nx, ny, nz)
            off += 12
            if px < pmin[0]: pmin[0] = px
            if py < pmin[1]: pmin[1] = py
            if pz < pmin[2]: pmin[2] = pz
            if px > pmax[0]: pmax[0] = px
            if py > pmax[1]: pmax[1] = py
            if pz > pmax[2]: pmax[2] = pz

    tri_count = major_seg * minor_seg * 2
    idx_count = tri_count * 3
    idx = bytearray(idx_count * 4)
    stride = minor_seg + 1
    ioff = 0
    for i in range(major_seg):
        row0 = i * stride
        row1 = (i + 1) * stride
        for j in range(minor_seg):
            a = row0 + j
            b = row1 + j
            c = row1 + j + 1
            d = row0 + j + 1
            # Outward CCW winding matching vertex normals (dP/dv x dP/du points outward).
            struct.pack_into("<IIIIII", idx, ioff, a, c, b, a, d, c)
            ioff += 24

    bin_blob = bytes(pos) + bytes(nrm) + bytes(idx)
    while len(bin_blob) % 4:
        bin_blob += b"\x00"

    gltf = {
        "asset": {"version": "2.0", "generator": "frame3d-bench"},
        "scene": 0,
        "scenes": [{"nodes": [0]}],
        "nodes": [{"mesh": 0, "name": "Torus524K"}],
        "materials": [{
            "name": "BrushedSteel",
            "pbrMetallicRoughness": {
                "baseColorFactor": [0.78, 0.80, 0.84, 1.0],
                "metallicFactor": 0.75,
                "roughnessFactor": 0.28,
            },
        }],
        "meshes": [{
            "name": "Torus524K",
            "primitives": [{
                "attributes": {"POSITION": 0, "NORMAL": 1},
                "indices": 2,
                "material": 0,
            }],
        }],
        "buffers": [{"byteLength": len(bin_blob)}],
        "bufferViews": [
            {"buffer": 0, "byteOffset": 0, "byteLength": len(pos), "target": 34962},
            {"buffer": 0, "byteOffset": len(pos), "byteLength": len(nrm), "target": 34962},
            {"buffer": 0, "byteOffset": len(pos) + len(nrm), "byteLength": len(idx), "target": 34963},
        ],
        "accessors": [
            {"bufferView": 0, "componentType": 5126, "count": v_count, "type": "VEC3", "min": pmin, "max": pmax},
            {"bufferView": 1, "componentType": 5126, "count": v_count, "type": "VEC3"},
            {"bufferView": 2, "componentType": 5125, "count": idx_count, "type": "SCALAR"},
        ],
    }
    json_bytes = json.dumps(gltf, separators=(",", ":")).encode("utf-8")
    while len(json_bytes) % 4:
        json_bytes += b" "

    total_len = 12 + 8 + len(json_bytes) + 8 + len(bin_blob)
    glb = (
        struct.pack("<4sII", b"glTF", 2, total_len)
        + struct.pack("<I4s", len(json_bytes), b"JSON")
        + json_bytes
        + struct.pack("<I4s", len(bin_blob), b"BIN\x00")
        + bin_blob
    )
    out_path.write_bytes(glb)


def ensure_assets() -> dict[str, Path]:
    ASSETS_DIR.mkdir(parents=True, exist_ok=True)
    paths: dict[str, Path] = {}
    for name, url in KHRONOS_MODELS.items():
        dst = ASSETS_DIR / name
        if not dst.exists():
            cached = LOCAL_CACHE / name
            if cached.exists():
                print(f"Copying cached {name}...", flush=True)
                shutil.copy2(cached, dst)
            else:
                print(f"Downloading {name} from KhronosGroup/glTF-Sample-Assets...", flush=True)
                tmp = dst.with_suffix(".part")
                urllib.request.urlretrieve(url, tmp)
                tmp.replace(dst)
        paths[name] = dst
    torus = ASSETS_DIR / "torus-524k.glb"
    generate_torus_524k(torus)
    paths["torus-524k.glb"] = torus
    return paths


if __name__ == "__main__":
    for name, p in ensure_assets().items():
        print(f"  {name:22s} {p.stat().st_size / (1024 * 1024):6.2f} MB")
