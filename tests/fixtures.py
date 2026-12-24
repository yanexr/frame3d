import json
import struct
import subprocess
import sys
import tempfile
import zlib
from pathlib import Path


def fixture(directory, external=False):
    directory = Path(directory)
    binary = bytearray()
    views = []
    accessors = []

    def floats(values, width, minimum=None, maximum=None):
        offset = len(binary)
        binary.extend(struct.pack(f"<{len(values)}f", *values))
        views.append({"buffer": 0, "byteOffset": offset, "byteLength": len(binary) - offset})
        accessor = {
            "bufferView": len(views) - 1, "componentType": 5126,
            "count": len(values) // width, "type": ["", "SCALAR", "VEC2", "VEC3"][width],
        }
        if minimum is not None:
            accessor.update(min=minimum, max=maximum)
        accessors.append(accessor)
        return len(accessors) - 1

    a, b, c, d = (-0.55, -0.5, 0.35), (0.55, -0.5, 0.35), (-0.15, 0.65, 0.1), (0.04, -0.4, -0.55)
    verts = [a, b, c, b, d, c, d, a, c, a, d, b]
    positions = floats([x for vertex in verts for x in vertex], 3, [-0.55, -0.5, -0.55], [0.55, 0.65, 0.35])
    uv = floats([0, 0, 1, 0, 0.5, 1] * 4, 2)
    times = floats([0, 1], 1, [0], [1])
    translations = floats([0, 0, 0, 0.6, 0, 0], 3)
    scales = floats([1, 1, 1, 1.4, 1.4, 1.4], 3)
    document = {
        "asset": {"version": "2.0"},
        "scene": 0,
        "scenes": [{"name": "Primary", "nodes": [0]}, {"name": "Alternate", "nodes": [1]}],
        "nodes": [{"mesh": 0, "name": "Wedge"}, {"mesh": 0, "name": "Offset", "translation": [0.2, 0, 0.3],
                                                     "rotation": [0, 0.7071068, 0, 0.7071068]}],
        "meshes": [{"primitives": [{"attributes": {"POSITION": positions, "TEXCOORD_0": uv}, "material": 0}]}],
        "buffers": [{"byteLength": len(binary)}],
        "bufferViews": views,
        "accessors": accessors,
        "materials": [{
            "name": "Copper", "doubleSided": True,
            "pbrMetallicRoughness": {"baseColorFactor": [0.8, 0.27, 0.09, 1], "metallicFactor": 0.2, "roughnessFactor": 0.55},
        }],
        "animations": [
            {"name": name, "samplers": [{"input": times, "output": values}],
             "channels": [{"sampler": 0, "target": {"node": 0, "path": channel}}]}
            for name, values, channel in [("Slide", translations, "translation"), ("Grow", scales, "scale")]
        ],
    }

    if external:
        def chunk(name, data):
            return struct.pack(">I", len(data)) + name + data + struct.pack(">I", zlib.crc32(name + data))

        png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", 1, 1, 8, 2, 0, 0, 0))
        png += chunk(b"IDAT", zlib.compress(b"\0\x31\xf0\xc1")) + chunk(b"IEND", b"")
        (directory / "surface image.png").write_bytes(png)
        (directory / "mesh data.bin").write_bytes(binary)
        document["images"] = [{"uri": "surface%20image.png"}]
        document["textures"] = [{"source": 0}]
        document["materials"][0]["pbrMetallicRoughness"]["baseColorTexture"] = {"index": 0}
        document["buffers"][0]["uri"] = "mesh%20data.bin"
        path = directory / "wedge.gltf"
        path.write_text(json.dumps(document))
        return path

    manifest = json.dumps(document, separators=(",", ":")).encode()
    manifest += b" " * (-len(manifest) % 4)
    path = directory / "wedge.glb"
    path.write_bytes(
        struct.pack("<4sII", b"glTF", 2, 28 + len(manifest) + len(binary))
        + struct.pack("<I4s", len(manifest), b"JSON") + manifest
        + struct.pack("<I4s", len(binary), b"BIN\0") + binary
    )
    return path


def assembly_fixture(directory):
    """Multi-part glTF with hierarchy and KHR_materials_variants for selection, variant, and explode tests."""
    directory = Path(directory)
    # Unit cube (8 verts, 36 indices) with flat-friendly positions.
    corners = [
        (-0.35, -0.35, -0.35), (0.35, -0.35, -0.35), (0.35, 0.35, -0.35), (-0.35, 0.35, -0.35),
        (-0.35, -0.35, 0.35), (0.35, -0.35, 0.35), (0.35, 0.35, 0.35), (-0.35, 0.35, 0.35),
    ]
    tris = [
        4, 5, 6, 4, 6, 7, 1, 0, 3, 1, 3, 2,
        0, 4, 7, 0, 7, 3, 5, 1, 2, 5, 2, 6,
        3, 7, 6, 3, 6, 2, 0, 1, 5, 0, 5, 4,
    ]
    vbytes = struct.pack(f"<{len(corners) * 3}f", *(c for p in corners for c in p))
    ibytes = struct.pack(f"<{len(tris)}H", *tris)
    binary = vbytes + ibytes
    document = {
        "asset": {"version": "2.0"},
        "extensionsUsed": ["KHR_materials_variants"],
        "extensions": {
            "KHR_materials_variants": {
                "variants": [{"name": "Copper"}, {"name": "Emerald"}],
            }
        },
        "scene": 0,
        "scenes": [{"name": "Assembly", "nodes": [0]}],
        "nodes": [
            {"name": "Root", "children": [1, 2]},
            {"name": "LeftPart", "mesh": 0, "translation": [-0.8, 0.0, 0.0]},
            {"name": "RightPart", "mesh": 0, "translation": [0.8, 0.0, 0.0]},
        ],
        "meshes": [{
            "name": "Block",
            "primitives": [{
                "attributes": {"POSITION": 0},
                "indices": 1,
                "material": 0,
                "extensions": {
                    "KHR_materials_variants": {
                        "mappings": [
                            {"material": 0, "variants": [0]},
                            {"material": 1, "variants": [1]},
                        ]
                    }
                },
            }],
        }],
        "materials": [
            {"name": "Copper", "pbrMetallicRoughness": {"baseColorFactor": [0.85, 0.25, 0.08, 1], "metallicFactor": 0.2, "roughnessFactor": 0.5}},
            {"name": "Emerald", "pbrMetallicRoughness": {"baseColorFactor": [0.08, 0.85, 0.22, 1], "metallicFactor": 0.1, "roughnessFactor": 0.45}},
        ],
        "buffers": [{"byteLength": len(binary)}],
        "bufferViews": [
            {"buffer": 0, "byteOffset": 0, "byteLength": len(vbytes), "target": 34962},
            {"buffer": 0, "byteOffset": len(vbytes), "byteLength": len(ibytes), "target": 34963},
        ],
        "accessors": [
            {"bufferView": 0, "componentType": 5126, "type": "VEC3", "count": len(corners),
             "min": [-0.35, -0.35, -0.35], "max": [0.35, 0.35, 0.35]},
            {"bufferView": 1, "componentType": 5123, "type": "SCALAR", "count": len(tris)},
        ],
    }
    manifest = json.dumps(document, separators=(",", ":")).encode()
    manifest += b" " * (-len(manifest) % 4)
    binary += b"\0" * (-len(binary) % 4)
    path = directory / "assembly.glb"
    path.write_bytes(
        struct.pack("<4sII", b"glTF", 2, 28 + len(manifest) + len(binary))
        + struct.pack("<I4s", len(manifest), b"JSON") + manifest
        + struct.pack("<I4s", len(binary), b"BIN\0") + binary
    )
    return path


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as working:
        model = fixture(working)
        assembly = assembly_fixture(working)
        subprocess.run([sys.argv[1], str(model), str(assembly), sys.argv[2]], check=True)
