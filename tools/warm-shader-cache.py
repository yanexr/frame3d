#!/usr/bin/env python3
"""Pre-warm Mesa's single-file llvmpipe shader cache during Docker image build.

Generates tiny synthetic glTF assets exercising the main ubershader material
variants (opaque, textured, double-sided, alpha-mask, alpha-blend, skinned,
morph targets, and translucent clear) so cold CPU container starts skip LLVM
JIT compilation for common scenes.
"""

import json
import os
import struct
import subprocess
import sys
import tempfile
import zlib
from pathlib import Path


def png_1x1(r: int, g: int, b: int, a: int) -> bytes:
    def chunk(name: bytes, data: bytes) -> bytes:
        return struct.pack(">I", len(data)) + name + data + struct.pack(">I", zlib.crc32(name + data))

    return (
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", struct.pack(">IIBBBBB", 1, 1, 8, 6, 0, 0, 0))
        + chunk(b"IDAT", zlib.compress(bytes([0, r, g, b, a])))
        + chunk(b"IEND", b"")
    )


def write_glb(path: Path, doc: dict, binary: bytes) -> Path:
    manifest = json.dumps(doc, separators=(",", ":")).encode()
    manifest += b" " * (-len(manifest) % 4)
    binary = bytes(binary) + b"\0" * (-len(binary) % 4)
    path.write_bytes(
        struct.pack("<4sII", b"glTF", 2, 28 + len(manifest) + len(binary))
        + struct.pack("<I4s", len(manifest), b"JSON")
        + manifest
        + struct.pack("<I4s", len(binary), b"BIN\0")
        + binary
    )
    return path


def build_warmup_glb(path: Path) -> Path:
    binary = bytearray()
    views = []
    accessors = []

    def add_view(raw: bytes, target: int | None = None) -> int:
        while len(binary) % 4:
            binary.append(0)
        offset = len(binary)
        binary.extend(raw)
        view = {"buffer": 0, "byteOffset": offset, "byteLength": len(raw)}
        if target is not None:
            view["target"] = target
        views.append(view)
        return len(views) - 1

    def add_floats(values, width: int, minimum=None, maximum=None, target=None) -> int:
        v = add_view(struct.pack(f"<{len(values)}f", *values), target)
        acc = {
            "bufferView": v,
            "componentType": 5126,
            "count": len(values) // width,
            "type": {1: "SCALAR", 2: "VEC2", 3: "VEC3", 4: "VEC4", 16: "MAT4"}[width],
        }
        if minimum is not None:
            acc["min"] = minimum
            acc["max"] = maximum
        accessors.append(acc)
        return len(accessors) - 1

    def add_u16_vec4(values) -> int:
        v = add_view(struct.pack(f"<{len(values)}H", *values), 34962)
        accessors.append({"bufferView": v, "componentType": 5123, "count": len(values) // 4, "type": "VEC4"})
        return len(accessors) - 1

    pos = add_floats([-0.5, -0.5, 0.0, 0.5, -0.5, 0.0, 0.0, 0.5, 0.0], 3, [-0.5, -0.5, 0.0], [0.5, 0.5, 0.0], 34962)
    norm = add_floats([0.0, 0.0, 1.0] * 3, 3, target=34962)
    uv = add_floats([0.0, 0.0, 1.0, 0.0, 0.5, 1.0], 2, target=34962)
    morph_delta = add_floats([0.0, 0.1, 0.0] * 3, 3, [0.0, 0.1, 0.0], [0.0, 0.1, 0.0], 34962)
    joints = add_u16_vec4([0, 0, 0, 0] * 3)
    weights = add_floats([1.0, 0.0, 0.0, 0.0] * 3, 4, target=34962)
    ibm = add_floats([1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1], 16)
    times = add_floats([0.0, 1.0], 1, [0.0], [1.0])
    morph_w = add_floats([0.0, 1.0], 1)
    img_view = add_view(png_1x1(180, 140, 100, 180))

    materials = [
        {"name": "opaque", "pbrMetallicRoughness": {"baseColorFactor": [0.7, 0.5, 0.3, 1.0]}},
        {
            "name": "textured_ds",
            "doubleSided": True,
            "pbrMetallicRoughness": {
                "baseColorTexture": {"index": 0},
                "metallicRoughnessTexture": {"index": 0},
            },
            "normalTexture": {"index": 0},
            "occlusionTexture": {"index": 0},
            "emissiveTexture": {"index": 0},
            "emissiveFactor": [0.1, 0.1, 0.1],
        },
        {
            "name": "sheen",
            "extensions": {"KHR_materials_sheen": {"sheenColorFactor": [0.5, 0.5, 0.5], "sheenRoughnessFactor": 0.4}},
            "pbrMetallicRoughness": {"baseColorTexture": {"index": 0}},
        },
        {
            "name": "alpha_mask",
            "alphaMode": "MASK",
            "alphaCutoff": 0.5,
            "pbrMetallicRoughness": {"baseColorTexture": {"index": 0}},
        },
        {
            "name": "alpha_blend",
            "alphaMode": "BLEND",
            "pbrMetallicRoughness": {"baseColorFactor": [0.4, 0.6, 0.8, 0.5]},
        },
        {
            "name": "unlit",
            "extensions": {"KHR_materials_unlit": {}},
            "pbrMetallicRoughness": {"baseColorFactor": [0.9, 0.9, 0.9, 1.0]},
        },
        {
            "name": "clearcoat",
            "extensions": {
                "KHR_materials_clearcoat": {"clearcoatFactor": 0.8, "clearcoatRoughnessFactor": 0.1},
            },
            "pbrMetallicRoughness": {"baseColorFactor": [0.8, 0.2, 0.2, 1.0], "roughnessFactor": 0.2},
        },
        {
            "name": "transmission",
            "extensions": {
                "KHR_materials_transmission": {"transmissionFactor": 0.85},
                "KHR_materials_ior": {"ior": 1.5},
            },
            "pbrMetallicRoughness": {"baseColorFactor": [0.9, 0.95, 1.0, 1.0], "roughnessFactor": 0.05},
        },
    ]

    meshes = [
        {
            "primitives": [
                {"attributes": {"POSITION": pos}, "material": 0},
                *[
                    {"attributes": {"POSITION": pos, "NORMAL": norm, "TEXCOORD_0": uv}, "material": m}
                    for m in range(len(materials))
                ],
            ]
        },
        {
            "primitives": [
                {
                    "attributes": {
                        "POSITION": pos,
                        "NORMAL": norm,
                        "TEXCOORD_0": uv,
                        "JOINTS_0": joints,
                        "WEIGHTS_0": weights,
                    },
                    "material": 1,
                }
            ]
        },
        {
            "weights": [0.0],
            "primitives": [
                {
                    "attributes": {"POSITION": pos, "NORMAL": norm},
                    "targets": [{"POSITION": morph_delta}],
                    "material": 0,
                }
            ],
        },
    ]

    doc = {
        "asset": {"version": "2.0"},
        "extensionsUsed": [
            "KHR_materials_unlit",
            "KHR_materials_sheen",
            "KHR_materials_clearcoat",
            "KHR_materials_transmission",
            "KHR_materials_ior",
        ],
        "scene": 0,
        "scenes": [{"nodes": [0, 1, 2, 3]}],
        "nodes": [
            {"name": "static", "mesh": 0},
            {"name": "joint0"},
            {"name": "skinned", "mesh": 1, "skin": 0, "translation": [0.2, 0.0, 0.0]},
            {"name": "morphed", "mesh": 2, "translation": [-0.2, 0.0, 0.0]},
        ],
        "skins": [{"inverseBindMatrices": ibm, "joints": [1]}],
        "meshes": meshes,
        "materials": materials,
        "images": [{"bufferView": img_view, "mimeType": "image/png"}],
        "textures": [{"source": 0}],
        "buffers": [{"byteLength": len(binary)}],
        "bufferViews": views,
        "accessors": accessors,
        "animations": [
            {
                "name": "Warm",
                "samplers": [{"input": times, "output": morph_w}],
                "channels": [{"sampler": 0, "target": {"node": 3, "path": "weights"}}],
            }
        ],
    }
    return write_glb(path, doc, binary)


def main() -> int:
    if len(sys.argv) != 3:
        print("usage: warm-shader-cache.py <frame3d-bin> <cache-dir>", file=sys.stderr)
        return 2
    binary = sys.argv[1]
    cache_dir = Path(sys.argv[2])
    cache_dir.mkdir(parents=True, exist_ok=True)
    env = dict(
        os.environ,
        MESA_SHADER_CACHE_DIR=str(cache_dir),
        MESA_DISK_CACHE_SINGLE_FILE="true",
    )
    env.pop("MESA_SHADER_CACHE_DISABLE", None)

    with tempfile.TemporaryDirectory() as tmp:
        tmp_dir = Path(tmp)
        glb = build_warmup_glb(tmp_dir / "warmup.glb")
        jobs = [
            {"id": "default", "input": str(glb), "output": str(tmp_dir / "f0.png"), "size": 16, "force": True},
            {"id": "transparent", "input": str(glb), "output": str(tmp_dir / "f1.png"), "size": 16, "transparent": True, "force": True},
            {"id": "clip", "input": str(glb), "output": str(tmp_dir / "f2.png"), "size": 16, "clip_index": 0, "time": 0.5, "force": True},
            # Warm IBLPrefilterContext, physical/glossy/shadow-catcher floors, spotlights, PCSS shadows, backdrops, SSAO/bloom/AgX.
            {"id": "gallery", "input": str(glb), "output": str(tmp_dir / "f3.png"), "size": 16, "preset": "gallery", "force": True},
            {"id": "product", "input": str(glb), "output": str(tmp_dir / "f4.png"), "size": 16, "preset": "product", "force": True},
            {"id": "product-trans", "input": str(glb), "output": str(tmp_dir / "f4t.png"), "size": 16, "preset": "product", "transparent": True, "force": True},
            {"id": "backlit", "input": str(glb), "output": str(tmp_dir / "f5.png"), "size": 16, "preset": "backlit", "force": True},
            {"id": "blueprint", "input": str(glb), "output": str(tmp_dir / "f6.png"), "size": 16, "preset": "blueprint", "force": True},
            {"id": "limelight", "input": str(glb), "output": str(tmp_dir / "f7.png"), "size": 16, "preset": "limelight", "force": True},
            {"id": "material-drape", "input": str(glb), "output": str(tmp_dir / "f8.png"), "size": 16, "material": "drape", "force": True},
        ]
        for idx, style in enumerate(
            ["clay", "wireframe", "clay-wire", "normals", "toon", "uv-checker",
             "parts", "part-id", "xray", "zebra", "matcap", "depth",
             "depth-color", "silhouette", "linework"]
        ):
            jobs.append({
                "id": f"style-{style}",
                "input": str(glb),
                "output": str(tmp_dir / f"s{idx}.png"),
                "size": 16,
                "style": style,
                "force": True,
            })
        payload = "\n".join(json.dumps(j) for j in jobs) + "\n"
        subprocess.run(
            [binary, "batch", "--device", "cpu", "--fail-fast"],
            input=payload,
            text=True,
            env=env,
            check=True,
            stdout=subprocess.DEVNULL,
        )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
