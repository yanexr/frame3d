import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import frame3d  # noqa: E402


STL_TRI = (
    b"solid tri\n"
    b"facet normal 0 0 1\n"
    b"  outer loop\n"
    b"    vertex 0 0 0\n"
    b"    vertex 1 0 0\n"
    b"    vertex 0 1 0\n"
    b"  endloop\n"
    b"endfacet\n"
    b"endsolid tri\n"
)


class PythonBindingTest(unittest.TestCase):
    def test_version_and_in_memory_render(self):
        self.assertTrue(frame3d.version().startswith("2."))
        with frame3d.Asset.from_bytes(STL_TRI, label="tri.stl") as asset:
            info = asset.info()
            self.assertEqual(info["format"], "stl")
            self.assertEqual(info["stats"]["triangle_count"], 1)
            with frame3d.Renderer(device="auto") as renderer:
                self.assertIn(renderer.adapter.device, (frame3d.Device.CPU, frame3d.Device.GPU))
                rgba = renderer.render_rgba(asset, size=(96, 64), transparent=True)
                self.assertEqual((rgba.width, rgba.height, len(rgba.pixels)), (96, 64, 96 * 64 * 4))
                self.assertEqual(rgba.pixels[3], 0)
                self.assertGreater(sum(1 for a in rgba.pixels[3::4] if a == 255), 50)

                png = renderer.render_bytes(asset, format="png", size=64, style="clay", transparent=True)
                self.assertTrue(png.startswith(b"\x89PNG\r\n\x1a\n"))

                webp = renderer.render_bytes(asset, format="webp", webp_quality=80, size=64)
                self.assertEqual(webp[:4], b"RIFF")
                self.assertEqual(webp[8:12], b"WEBP")

                jpg = renderer.render_bytes(asset, format="jpg", quality=88, size=64)
                self.assertEqual(jpg[:2], b"\xff\xd8")

                gif = renderer.render_bytes(asset, format="gif", size=64)
                self.assertTrue(gif.startswith(b"GIF89a"))

                # Scene preset & view support + animation encoding + GLB export
                preset_png = renderer.render_bytes(asset, preset="gallery", view="hero", format="png", size=64)
                self.assertTrue(preset_png.startswith(b"\x89PNG\r\n\x1a\n"))

                f1 = renderer.render_rgba(asset, size=48, azimuth=0, transparent=True)
                f2 = renderer.render_rgba(asset, size=48, azimuth=90, transparent=True)
                enc_png = frame3d.encode_image(f1, format="png")
                self.assertTrue(enc_png.startswith(b"\x89PNG\r\n\x1a\n"))
                anim_webp = frame3d.encode_animation([f1, f2], format="webp", fps=12)
                self.assertEqual(anim_webp[:4], b"RIFF")
                self.assertIn(b"ANIM", anim_webp[:64])
                anim_gif = frame3d.encode_animation([f1, f2], format="gif", fps=12)
                self.assertTrue(anim_gif.startswith(b"GIF89a"))

                glb = asset.to_glb()
                self.assertTrue(glb.startswith(b"glTF"))

    def test_material_library(self):
        import tempfile
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "library.gltf"
            path.write_text('{"asset":{"version":"2.0"},"materials":[{"name":"Paint"}]}')
            with frame3d.Asset.load_material(path, "drape") as asset:
                self.assertEqual(asset.info()["stats"]["primitive_count"], 2)
            with frame3d.Asset.from_bytes(path.read_bytes(), label="paint.gltf") as asset:
                self.assertEqual(asset.info()["stats"]["primitive_count"], 1)

    def test_error_handling(self):
        with self.assertRaises(frame3d.Frame3DError):
            frame3d.Asset.from_bytes(b"not a valid 3d file", label="bad.glb")

    def test_fast_inspect_and_quick_info(self):
        import json
        import struct
        import tempfile
        import zlib
        with tempfile.TemporaryDirectory() as td:
            stl_path = Path(td) / "tri.stl"
            stl_path.write_bytes(STL_TRI)
            meta = frame3d.inspect(stl_path)
            self.assertEqual(meta["format"], "stl")
            self.assertEqual(meta["stats"]["triangle_count"], 1)
            q = frame3d.quick_info(stl_path)
            self.assertEqual(q.format, "stl")
            self.assertEqual(q.triangle_count, 1)
            self.assertEqual(q.vertex_count, 3)
            qm = frame3d.quick_info_bytes(STL_TRI, label="tri.stl")
            self.assertEqual((qm.format, qm.triangle_count, qm.vertex_count), ("stl", 1, 3))

            # Full inspect returns texture dimensions & MIME type; fast=True skips image decode.
            def png_chunk(name, data):
                return struct.pack(">I", len(data)) + name + data + struct.pack(">I", zlib.crc32(name + data))

            png_1x1 = (
                b"\x89PNG\r\n\x1a\n"
                + png_chunk(b"IHDR", struct.pack(">IIBBBBB", 1, 1, 8, 2, 0, 0, 0))
                + png_chunk(b"IDAT", zlib.compress(b"\0\x20\xf0\x40"))
                + png_chunk(b"IEND", b"")
            )
            (Path(td) / "tex.png").write_bytes(png_1x1)
            gltf_path = Path(td) / "tex.gltf"
            gltf_path.write_text(json.dumps({
                "asset": {"version": "2.0"},
                "images": [{"uri": "tex.png"}],
                "textures": [{"source": 0}],
                "materials": [{"pbrMetallicRoughness": {"baseColorTexture": {"index": 0}}}],
            }))
            full_meta = frame3d.inspect(gltf_path)
            self.assertEqual(full_meta["textures"][0]["width"], 1)
            self.assertEqual(full_meta["textures"][0]["height"], 1)
            self.assertEqual(full_meta["textures"][0]["mime_type"], "image/png")
            self.assertEqual(full_meta["stats"]["triangle_count"], 0)
            fast_meta = frame3d.inspect(gltf_path, fast=True)
            self.assertEqual(fast_meta["stats"]["texture_count"], 1)
            mem_meta = frame3d.inspect_bytes(b'{"asset":{"version":"2.0"},"materials":[{"name":"M"}]}', label="m.gltf")
            self.assertEqual(mem_meta["stats"]["triangle_count"], 0)

    def test_preset_default_overrides(self):
        # Overriding a preset field back to its default value (e.g. preset="blueprint", style="pbr") must take effect.
        with frame3d.Asset.from_bytes(STL_TRI, label="tri.stl") as asset, frame3d.Renderer(device="auto") as renderer:
            bp = renderer.render_rgba(asset, size=48, preset="blueprint")
            bp_pbr = renderer.render_rgba(asset, size=48, preset="blueprint", style="pbr")
            self.assertNotEqual(bp.pixels, bp_pbr.pixels, "style='pbr' failed to override preset='blueprint'")


if __name__ == "__main__":
    unittest.main()
