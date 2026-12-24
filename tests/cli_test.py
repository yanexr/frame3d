import io
import json
import math
import os
import struct
import subprocess
import sys
import tempfile
import unittest
import zipfile
import zlib
from pathlib import Path

from PIL import Image, ImageChops, ImageFilter

from fixtures import assembly_fixture, fixture

CLI = str(Path(sys.argv.pop(1)).resolve())


class CliTest(unittest.TestCase):
    def setUp(self):
        workspace = tempfile.TemporaryDirectory()
        self.addCleanup(workspace.cleanup)
        self.directory = Path(workspace.name)
        self.model = fixture(self.directory)

    def run_cli(self, *args, env=None, ok=True):
        process = subprocess.run([CLI, *map(str, args)], cwd=self.directory, env=env, capture_output=True,
                                 text=True, timeout=60)
        if ok:
            self.assertEqual(process.returncode, 0, process.stderr)
        else:
            self.assertNotEqual(process.returncode, 0)
        return process

    def test_inspect_without_vulkan(self):
        env = dict(os.environ, VK_DRIVER_FILES="/nonexistent")
        info = json.loads(self.run_cli("inspect", self.model, "--json", env=env).stdout)
        self.assertEqual(info["format"], "glb")
        self.assertEqual(info["default_scene"], 0)
        self.assertEqual(info["materials"], [{"id": 0, "name": "Copper"}])
        self.assertEqual(info["nodes"][0], {"id": 0, "name": "Wedge", "parent": None, "mesh": 0, "has_mesh": True})
        self.assertEqual(info["clips"][1], {"id": 1, "name": "Grow", "duration_seconds": 1})
        self.assertGreater(info["stats"]["vertex_count"], 0)
        self.assertGreater(info["stats"]["triangle_count"], 0)
        self.assertEqual(info["stats"]["mesh_count"], 1)
        self.assertEqual(info["stats"]["texture_count"], 0)
        self.assertTrue(info["stats"]["has_uvs"])
        self.assertFalse(info["stats"]["has_textures"])
        self.assertEqual(len(info["meshes"]), 1)
        self.assertIsNotNone(info["bounds"])
        self.assertTrue(all(s >= 0 for s in info["bounds"]["size"]))
        self.assertGreater(max(info["bounds"]["size"]), 0.5)
        self.assertEqual(self.run_cli("--version").stdout.strip(), "2.0.0")

    def test_transparent_animation_and_machine_output(self):
        for time, path in [("0", "pose0.png"), ("0.75", "pose1.png")]:
            payload = json.loads(self.run_cli("render", self.model, "--clip", "Grow", "--time", time,
                "--transparent", "--size", "160x128", "--device", "auto", "-o", path, "--json").stdout)
            self.assertEqual(payload["outputs"], [path])
            self.assertIn(payload["device"], ("cpu", "gpu"))
        with Image.open(self.directory / "pose0.png") as a, Image.open(self.directory / "pose1.png") as b:
            self.assertEqual(a.mode, "RGBA")
            self.assertEqual(a.size, (160, 128))
            self.assertEqual(a.getchannel("A").getextrema(), (0, 255))
            self.assertGreater(b.getchannel("A").histogram()[255], a.getchannel("A").histogram()[255])
            self.assertIsNotNone(ImageChops.difference(a.convert("RGB"), b.convert("RGB")).getbbox())

    def test_webp_gltf_with_external_resources(self):
        source = fixture(self.directory, external=True)
        ext_info = json.loads(self.run_cli("inspect", source, "--json").stdout)
        self.assertEqual(ext_info["format"], "gltf")
        self.assertEqual(ext_info["stats"]["texture_count"], 1)
        self.assertTrue(ext_info["stats"]["has_textures"])
        self.assertEqual(ext_info["textures"][0]["width"], 1)
        self.assertEqual(ext_info["textures"][0]["height"], 1)
        self.assertEqual(ext_info["textures"][0]["mime_type"], "image/png")
        self.run_cli("render", source, "--size", 128, "-o", "preview.webp")
        with Image.open(self.directory / "preview.webp") as shot:
            self.assertEqual((shot.format, shot.size), ("WEBP", (128, 128)))
            colors = list(shot.convert("RGB").getdata())
            self.assertGreater(sum(g > 30 and g > r * 1.25 for r, g, _ in colors), 25)

    def test_ext_texture_webp_input(self):
        webp_dir = self.directory / "webp-input"
        webp_dir.mkdir()
        source = fixture(webp_dir, external=True)
        doc = json.loads(source.read_text())
        tex = Image.new("RGB", (16, 16), (40, 235, 190))
        tex.save(webp_dir / "albedo.webp", format="WEBP", lossless=True)
        doc["extensionsUsed"] = ["EXT_texture_webp"]
        doc["images"] = [{"uri": "albedo.webp", "mimeType": "image/webp"}]
        doc["textures"] = [{"extensions": {"EXT_texture_webp": {"source": 0}}}]
        webp_gltf = webp_dir / "webp.gltf"
        webp_gltf.write_text(json.dumps(doc))
        self.run_cli("render", webp_gltf, "--size", 96, "-o", "from-webp.png")
        with Image.open(self.directory / "from-webp.png") as shot:
            colors = list(shot.convert("RGB").getdata())
            self.assertGreater(sum(g > 30 and g > r * 1.25 for r, g, _ in colors), 25)

    def test_labeled_contact_sheet_and_existing_output(self):
        result = self.run_cli("render", self.model, "--size", 96, "--view", "front", "--view", "right",
                              "--contact-sheet", "-o", "views.png", "--json")
        self.assertEqual(json.loads(result.stdout)["shots"], 2)
        path = self.directory / "views.png"
        original = path.read_bytes()
        with Image.open(path) as source:
            self.assertEqual(source.size, (216, 130))
            self.assertGreater(source.crop((8, 104, 104, 122)).getextrema()[0][1], 200)
            left = source.crop((8, 8, 104, 104)).convert("RGB")
            right = source.crop((112, 8, 208, 104)).convert("RGB")
            self.assertIsNotNone(ImageChops.difference(left, right).getbbox())
        error = self.run_cli("render", self.model, "-o", path, ok=False)
        self.assertIn("already exists", error.stderr)
        self.assertEqual(original, path.read_bytes())

    def test_neutral_default_and_technical_styles(self):
        catalog = json.loads(self.run_cli("presets", "--json").stdout)
        self.assertEqual(catalog["defaults"]["lighting"], "neutral")
        self.assertIn("orbit-grid", catalog["motion"])
        for style in ("depth-color", "silhouette", "linework", "blueprint"):
            self.run_cli("render", self.model, "--style", style, "--size", 80, "-o", style + ".png")
            with Image.open(self.directory / (style + ".png")) as im:
                self.assertEqual(im.getchannel("A").getextrema(), (0, 255))
                self.assertEqual(im.getpixel((0, 0))[3], 0)
                if style == "depth-color":
                    self.assertTrue(any(g > r+20 and b > r+20 for r, g, b, a in im.getdata() if a))
                if style == "silhouette":
                    self.assertEqual(set(im.getdata()), {(0, 0, 0, 0), (255, 255, 255, 255)})
        self.run_cli("render", self.model, "--size", 80, "-o", "default.png")
        self.run_cli("render", self.model, "--lighting", "neutral", "--floor", "none", "--transparent",
                     "--tone-mapper", "pbr-neutral", "--size", 80, "-o", "neutral.png")
        self.assertEqual((self.directory / "neutral.png").read_bytes(), (self.directory / "default.png").read_bytes())

    def test_material_previews(self):
        library = self.directory / "paint.gltf"
        library.write_text(json.dumps({"asset": {"version": "2.0"}, "materials": [{
            "pbrMetallicRoughness": {"baseColorFactor": [1, 0.1, 0.01, 1], "metallicFactor": 0}
        }]}))
        self.run_cli("render", library, "--size", 96, "-o", "auto.png")
        with Image.open(self.directory / "auto.png") as im:
            self.assertEqual(im.getpixel((0, 0))[3], 0)
            self.assertEqual(im.getpixel((48, 48))[3], 255)
            self.assertGreater(im.getpixel((48, 48))[0], im.getpixel((48, 48))[2])
        for shape in ("sphere", "table", "drape", "folds"):
            self.run_cli("render", self.model, "--material", shape, "--size", 96, "-o", shape + ".png")
            with Image.open(self.directory / (shape + ".png")) as im:
                self.assertEqual(im.getchannel("A").getextrema(), (0, 255))
                self.assertEqual(im.getpixel((48, 48))[3], 255)
        # Regression test: flat material table must have upward (+Y) normals across every quad
        # (guards against strided vertex bufferView truncation on AMD Vulkan drivers).
        self.run_cli("render", library, "--material", "table", "--style", "normals",
                     "--azimuth", 35, "--elevation", 35, "--size", 96, "-o", "table-normals.png")
        with Image.open(self.directory / "table-normals.png") as tn:
            px = list(tn.convert("RGBA").getdata())
            inverted = sum(1 for r, g, b, a in px if a > 200 and g < 60 and r > 80 and b > 80)
            upward = sum(1 for r, g, b, a in px if a > 200 and g > 200)
            self.assertGreater(upward, 1000)
            self.assertEqual(inverted, 0, f"table normals had {inverted} inverted (-Y) pixels")
        maps = self.directory / "textures"
        maps.mkdir()
        Image.new("RGB", (16,16), (18, 245, 42)).save(maps/"paint_basecolor.png")
        Image.new("RGB", (16,16), (128, 128, 255)).save(maps/"paint_nor_gl.png")
        Image.new("L", (16,16), 150).save(maps/"paint_rough.png")
        for i, flags in enumerate((["--displacement", "0.12"], ["--height-map", maps/"paint_rough.png"])):
            self.run_cli("render", maps, "--material", "sphere", "--tiles", 2, "--size", 64,
                         "-o", f"map-{i}.png", *flags)
            with Image.open(self.directory / f"map-{i}.png") as im:
                r, g, b, a = im.getpixel((32,32))
                self.assertGreater(g, r)
        for args in (["--material", "unknown"], ["--material", "sphere", "--material-index", 4],
                     ["--tiles", 3], ["--material", "drape", "--displacement", 0.1],
                     ["--material", "sphere", "--tiles", 0]):
            self.run_cli("render", self.model, "-o", "bad.png", *args, ok=False)
        Image.new("RGB", (8,8)).save(maps/"other_diff.png")
        self.run_cli("render", maps, "--material", "sphere", "-o", "bad.png", ok=False)

    def test_velvet_fold_highlights(self):
        library = self.directory / "velvet.gltf"
        library.write_text(json.dumps({
            "asset": {"version": "2.0"},
            "extensionsUsed": ["KHR_materials_sheen"],
            "materials": [{
                "pbrMetallicRoughness": {"baseColorFactor": [0.4, 0.03, 0.05, 1],
                                         "metallicFactor": 0, "roughnessFactor": 1},
                "extensions": {"KHR_materials_sheen": {
                    "sheenColorFactor": [1, 0.31658, 0.39531], "sheenRoughnessFactor": 0.23913
                }}
            }]
        }))
        self.run_cli("render", library, "--material", "folds", "--preset", "surface",
                     "--msaa", 4, "--size", "760x380", "--exposure", 0.19, "-o", "velvet.png")
        with Image.open(self.directory / "velvet.png") as im:
            self.assertGreater(im.getchannel("R").getextrema()[1], 100)
            # A white glint in a dark red crease spikes well above nearby green values.
            green = im.getchannel("G")
            spikes = ImageChops.subtract(green, green.filter(ImageFilter.MedianFilter(5)))
            self.assertLess(spikes.getextrema()[1], 65)

    def test_surface_crops_and_drape(self):
        for shape in ("folds", "table"):
            self.run_cli("render", self.model, "--material", shape, "--preset", "surface",
                         "--size", "304x152", "--force", "-o", "wide.png")
            with Image.open(self.directory / "wide.png") as im:
                self.assertEqual(im.size, (304, 152))
                self.assertEqual(im.convert("RGBA").getchannel("A").getextrema(), (255, 255))
                if shape == "folds":
                    lo, hi = im.convert("L").getextrema()
                    self.assertGreater(hi-lo, 25)
        self.run_cli("render", self.model, "--material", "drape", "--size", "180x190", "-o", "hem.png")
        with Image.open(self.directory / "hem.png") as im:
            alpha = im.getchannel("A")
            # The centre of the hem should clear the two hanging corners.
            centre = alpha.crop((80, 0, 100, 190)).getbbox()[3]
            for a, b in ((0, 62), (118, 180)):
                self.assertGreater(alpha.crop((a, 0, b, 190)).getbbox()[3], centre + 10)

    def test_skinned_wire_and_pose_fit(self):
        # A joint translates the whole wedge far from its bind pose.
        source = fixture(self.directory, external=True)
        doc = json.loads(source.read_text())
        binary = self.directory / "mesh data.bin"
        data = bytearray(binary.read_bytes())
        attrs = doc["meshes"][0]["primitives"][0]["attributes"]
        for key, component, packed in (("JOINTS_0", 5121, bytes(4)),
                                       ("WEIGHTS_0", 5126, struct.pack("<4f", 1,0,0,0))):
            attrs[key] = len(doc["accessors"])
            doc["accessors"].append({"bufferView": len(doc["bufferViews"]), "componentType": component,
                                     "count": 12, "type": "VEC4"})
            doc["bufferViews"].append({"buffer": 0, "byteOffset": len(data), "byteLength": 12 * len(packed)})
            data.extend(packed * 12)
        binary.write_bytes(data)
        doc["buffers"][0]["byteLength"] = len(data)
        doc["nodes"][0]["skin"] = 0
        doc["nodes"].append({"name": "joint", "translation": [4, 3, 0]})
        doc["scenes"][0]["nodes"].append(2)
        doc["skins"] = [{"joints": [2]}]
        doc["animations"][0]["channels"][0]["target"]["node"] = 2
        source.write_text(json.dumps(doc))
        for style in ("clay", "clay-wire", "wireframe"):
            self.run_cli("render", source, "--style", style, "--view", "front", "--size", 128,
                         "-o", style + ".png")
            with Image.open(self.directory / (style + ".png")) as im:
                x, y, right, bottom = im.getchannel("A").getbbox()
                self.assertGreater(right-x, 96)
                self.assertLess(abs(x+right-128), 5)
                self.assertLess(abs(y+bottom-128), 5)
        self.run_cli("render", source, "--clip", "Slide", "--frames", 3, "--style", "clay-wire",
                     "--size", 128, "--output-dir", "poses")
        for frame in (self.directory / "poses").glob("*.png"):
            with Image.open(frame) as im:
                x, y, right, bottom = im.getchannel("A").getbbox()
                self.assertTrue(0 < x < right < 128 and 0 < y < bottom < 128)

    def test_orthographic_scan_avoids_false_occlusion(self):
        path = fixture(self.directory, external=True)
        doc = json.loads(path.read_text())
        doc["nodes"][0]["scale"] = [450, 450, 450]
        path.write_text(json.dumps(doc))
        for flag in ("--ssao", "--no-ssao"):
            self.run_cli("render", path, "--preset", "maquette", flag, "--size", 128,
                         "-o", "ortho" + flag + ".png")
        with Image.open(self.directory / "ortho--ssao.png") as a, Image.open(self.directory / "ortho--no-ssao.png") as b:
            self.assertIsNone(ImageChops.difference(a.convert("RGB"), b.convert("RGB")).getbbox())

    def test_embedded_material(self):
        fixture(self.directory, external=True)
        png = (self.directory / "surface image.png").read_bytes()
        doc = {"asset": {"version": "2.0"}, "materials": [{"name": "First"}, {
            "pbrMetallicRoughness": {"baseColorTexture": {"index": 0}, "metallicFactor": 0}
        }], "textures": [{"source": 0}], "images": [{"mimeType": "image/png", "bufferView": 0}],
            "bufferViews": [{"buffer": 0, "byteLength": len(png)}], "buffers": [{"byteLength": len(png)}]}
        text = json.dumps(doc).encode()
        text += b" " * (-len(text) % 4)
        png += bytes(-len(png) % 4)
        path = self.directory / "library.glb"
        path.write_bytes(struct.pack("<4sII", b"glTF", 2, 28+len(text)+len(png))
                         + struct.pack("<I4s",len(text),b"JSON") + text
                         + struct.pack("<I4s",len(png),b"BIN\0") + png)
        self.run_cli("render", path, "--material", "sphere", "--material-index", 1, "--size", 96,
                     "-o", "embedded.png")
        with Image.open(self.directory / "embedded.png") as im:
            red, green, blue, alpha = im.getpixel((48,48))
            self.assertEqual(alpha, 255)
            self.assertGreater(green, red+32)

    def test_push_in(self):
        self.run_cli("render", self.model, "--motion", "push-in", "--size", 128, "--frames", 3,
                     "--output-dir", "push")
        widths = []
        for frame in sorted((self.directory / "push").glob("*.png")):
            with Image.open(frame) as im:
                x, y, right, bottom = im.getchannel("A").getbbox()
                self.assertLess(abs(x+right-128), 5)
                self.assertLess(abs(y+bottom-128), 5)
                widths.append(right-x)
        self.assertEqual(len(widths), 3)
        self.assertTrue(widths[0] < widths[1] < widths[2])

    def test_grid_and_explode_camera(self):
        assembly = assembly_fixture(self.directory)
        def cameras(folder, *flags):
            self.run_cli("render", assembly, "--size", 48, "--data-pack", "--output-dir", folder, *flags)
            meta = json.loads((self.directory / folder / "camera.json").read_text())
            return [f["camera"] for f in meta["frames"]]

        grid = cameras("grid", "--motion", "orbit-grid", "--frames", 4, "--elevations=-30,0,45",
                       "--projection", "perspective")
        self.assertEqual(len(grid), 12)
        distance = math.dist(grid[0]["position"], grid[0]["target"])
        for i, cam in enumerate(grid):
            self.assertEqual(cam["target"], grid[0]["target"])
            self.assertAlmostEqual(math.dist(cam["position"], cam["target"]), distance)
            x, y, z = [a-b for a, b in zip(cam["position"], cam["target"])]
            self.assertAlmostEqual(math.degrees(math.asin(y/distance)), (-30, 0, 45)[i//4])
            self.assertAlmostEqual(math.degrees(math.atan2(x, z)), (0, 90, 180, -90)[i%4])
        for cam, sign in zip(cameras("poles", "--view", "top", "--view", "bottom"), (1, -1)):
            self.assertEqual(cam["up"], [0, 0, -sign])
        exp = cameras("explode", "--motion", "explode", "--preset", "exploded", "--frames", 8)
        for cam in exp:
            for field in ("target", "position", "orthographic_height"):
                self.assertEqual(cam[field], exp[0][field])
        def pixels(frame):
            with Image.open(self.directory / "explode" / f"frame-{frame:04}-part-id.png") as im:
                return im.tobytes()
        self.assertNotEqual(pixels(0), pixels(4))
        self.assertEqual(pixels(1), pixels(7))
        self.run_cli("render", self.model, "--motion", "turntable", "--elevations=0,30",
                     "--output-dir", "bad", ok=False)

    def test_depth_z_and_blueprint_plane(self):
        # The same flat sheet has constant axial depth, even at the edge of a perspective image.
        plane = self.directory / "plane.obj"
        plane.write_text("v -1 -1 0\nv 1 -1 0\nv 1 1 0\nv -1 1 0\nf 1 2 3\nf 1 3 4\n")
        camera = ("--camera-pos", "0,0,3", "--camera-target", "0,0,0", "--projection", "perspective",
                  "--fov", 50, "--size", 64)
        self.run_cli("render", plane, *camera, "--data-pack", "--format", "webp", "--output-dir", "plane")
        folder = self.directory / "plane"
        meta = json.loads((folder / "camera.json").read_text())
        self.assertEqual(meta["depth_encoding"]["units"], "scene")
        self.assertEqual(meta["depth_encoding"]["levels"], 2**24 - 1)
        frame = meta["frames"][0]
        self.assertEqual(frame["normals"], "normals.png")
        magic, size, scale, data = (folder / frame["depth_z"]).read_bytes().split(b"\n", 3)
        self.assertEqual((magic, size), (b"Pf", b"64 64"))
        z = struct.unpack(("<" if float(scale) < 0 else ">") + "4096f", data)
        self.assertEqual(z[0], 0)
        for x in (13, 32, 50):
            self.assertAlmostEqual(z[32*64+x], 3, places=5)
        self.run_cli("render", plane, *camera, "--style", "blueprint", "-o", "print.png")
        with Image.open(self.directory / "print.png") as im:
            self.assertEqual(len(set(im.crop((16, 16, 48, 48)).getdata())), 1, "triangle diagonal leaked into blueprint")

    def test_motion_files_and_errors(self):
        info = json.loads(self.run_cli("render", self.model, "--motion", "turntable", "--frames", 3, "--size", 64,
                              "--format", "webp", "--output-dir", "frames", "--json").stdout)
        self.assertEqual(info["shots"], 3)
        self.assertTrue(all((self.directory / name).is_file() for name in info["outputs"]))
        invalid = self.run_cli("render", self.model, "--clip", "Other", "-o", "bad.png", ok=False)
        self.assertIn("unknown animation clip", invalid.stderr)
        self.assertFalse((self.directory / "bad.png").exists())
        if info.get("device") == "cpu":
            unavailable = self.run_cli("render", self.model, "--device", "gpu", "-o", "gpu.png", ok=False)
            self.assertIn("hardware Vulkan adapter", unavailable.stderr)
        else:
            unavailable = self.run_cli("render", self.model, "--device", "cpu", "-o", "cpu.png", ok=False)
            self.assertIn("software Vulkan adapter", unavailable.stderr)

    def test_rejects_external_resource_path_traversal_and_symlink_escapes(self):
        model_dir = self.directory / "asset"
        nested_dir = model_dir / "nested"
        nested_dir.mkdir(parents=True)
        source = fixture(model_dir, external=True)
        base_doc = json.loads(source.read_text())
        secret_bin = self.directory / "secret.bin"
        secret_png = self.directory / "secret.png"
        secret_bin.write_bytes((model_dir / "mesh data.bin").read_bytes())
        secret_png.write_bytes((model_dir / "surface image.png").read_bytes())
        has_symlinks = True
        try:
            (model_dir / "escape.bin").symlink_to(secret_bin)
            (model_dir / "escape.png").symlink_to(secret_png)
            (model_dir / "escape_dir").symlink_to(self.directory)
        except OSError:
            has_symlinks = False

        traversal_uris = [
            "../secret.bin",
            "nested/../../secret.bin",
            "%2e%2e/secret.bin",
            "%2e%2e%2fsecret.bin",
            "..\\secret.bin",
            str(secret_bin),
            f"file://{secret_bin}",
        ]
        if has_symlinks:
            traversal_uris.extend(["escape.bin", "escape_dir/secret.bin"])
        for idx, bad_uri in enumerate(traversal_uris):
            doc = json.loads(json.dumps(base_doc))
            doc["buffers"][0]["uri"] = bad_uri
            bad_gltf = model_dir / f"bad-buf-{idx}.gltf"
            bad_gltf.write_text(json.dumps(doc))
            err = self.run_cli("inspect", bad_gltf, ok=False)
            self.assertNotEqual(err.returncode, 0, bad_uri)

        img_uris = ["../secret.png", "%2e%2e/secret.png"]
        if has_symlinks:
            img_uris.extend(["escape.png", "escape_dir/secret.png"])
        for idx, bad_uri in enumerate(img_uris):
            doc = json.loads(json.dumps(base_doc))
            doc["images"][0]["uri"] = bad_uri
            bad_gltf = model_dir / f"bad-img-{idx}.gltf"
            bad_gltf.write_text(json.dumps(doc))
            err = self.run_cli("inspect", bad_gltf, ok=False)
            self.assertNotEqual(err.returncode, 0, bad_uri)

        # Legitimate nested relative resources inside the model folder must still work.
        (nested_dir / "mesh.bin").write_bytes((model_dir / "mesh data.bin").read_bytes())
        (nested_dir / "albedo.png").write_bytes((model_dir / "surface image.png").read_bytes())
        good_doc = json.loads(json.dumps(base_doc))
        good_doc["buffers"][0]["uri"] = "nested/mesh.bin"
        good_doc["images"][0]["uri"] = "nested/albedo.png"
        good_gltf = model_dir / "nested.gltf"
        good_gltf.write_text(json.dumps(good_doc))
        self.run_cli("render", good_gltf, "--size", 64, "-o", "nested.png")
        self.assertTrue((self.directory / "nested.png").is_file())

    def test_rejects_malformed_and_untrusted_assets(self):
        empty = self.directory / "empty.glb"
        empty.write_bytes(b"")
        self.run_cli("inspect", empty, ok=False)
        self.run_cli("inspect", self.directory, ok=False)

        garbage = self.directory / "garbage.glb"
        garbage.write_bytes(b"not a glb at all" * 10)
        self.run_cli("inspect", garbage, ok=False)

        raw = self.model.read_bytes()
        truncated = self.directory / "truncated.glb"
        truncated.write_bytes(raw[: len(raw) // 2])
        self.run_cli("inspect", truncated, ok=False)

        bad_json = b"{not-json"
        bad_json += b" " * (-len(bad_json) % 4)
        malformed_glb = self.directory / "bad-json.glb"
        malformed_glb.write_bytes(
            struct.pack("<4sII", b"glTF", 2, 20 + len(bad_json))
            + struct.pack("<I4s", len(bad_json), b"JSON")
            + bad_json
        )
        self.run_cli("inspect", malformed_glb, ok=False)

        cyclic = self.directory / "cyclic.gltf"
        cyclic.write_text(json.dumps({
            "asset": {"version": "2.0"},
            "scenes": [{"nodes": [0]}],
            "nodes": [{"children": [1]}, {"children": [0]}],
        }))
        self.run_cli("inspect", cyclic, ok=False)

        deep_nodes = [{"children": [i + 1]} for i in range(599)] + [{}]
        deep = self.directory / "deep.gltf"
        deep.write_text(json.dumps({
            "asset": {"version": "2.0"},
            "scenes": [{"nodes": [0]}],
            "nodes": deep_nodes,
        }))
        err = self.run_cli("inspect", deep, ok=False)
        self.assertIn("depth", err.stderr)

        oob = self.directory / "oob.gltf"
        oob.write_text(json.dumps({
            "asset": {"version": "2.0"},
            "buffers": [{"byteLength": 12, "uri": "data:application/octet-stream;base64,AAAAAAAAAAAAAAAA"}],
            "bufferViews": [{"buffer": 0, "byteOffset": 8, "byteLength": 16}],
        }))
        self.run_cli("inspect", oob, ok=False)

        # Tiny PNG header claiming 30000x30000 pixels (decompression bomb).
        def png_chunk(name, data):
            return struct.pack(">I", len(data)) + name + data + struct.pack(">I", zlib.crc32(name + data))

        bomb_png = (
            b"\x89PNG\r\n\x1a\n"
            + png_chunk(b"IHDR", struct.pack(">IIBBBBB", 30000, 30000, 8, 2, 0, 0, 0))
            + png_chunk(b"IDAT", zlib.compress(b"\0\0\0\0"))
            + png_chunk(b"IEND", b"")
        )
        bomb_dir = self.directory / "bomb"
        bomb_dir.mkdir()
        bomb_src = fixture(bomb_dir, external=True)
        (bomb_dir / "surface image.png").write_bytes(bomb_png)
        err = self.run_cli("inspect", bomb_src, ok=False)
        self.assertIn("texture dimensions", err.stderr)

        # Data-URI PNG decompression bomb must also be rejected at inspect time.
        import base64
        data_bomb_doc = json.loads(bomb_src.read_text())
        data_bomb_doc["images"] = [{
            "uri": "data:image/png;base64," + base64.b64encode(bomb_png).decode("ascii"),
            "mimeType": "image/png",
        }]
        data_bomb_gltf = bomb_dir / "data-bomb.gltf"
        data_bomb_gltf.write_text(json.dumps(data_bomb_doc))
        err = self.run_cli("inspect", data_bomb_gltf, ok=False)
        self.assertIn("texture dimensions", err.stderr)

        # Oversized declared vertex count (Draco-style decompression bomb) rejected at inspect time.
        draco_bomb = self.directory / "draco-bomb.gltf"
        draco_bomb.write_text(json.dumps({
            "asset": {"version": "2.0"},
            "extensionsUsed": ["KHR_draco_mesh_compression"],
            "scenes": [{"nodes": [0]}],
            "nodes": [{"mesh": 0}],
            "meshes": [{"primitives": [{"attributes": {"POSITION": 0}}]}],
            "accessors": [{"componentType": 5126, "count": 50_000_000, "type": "VEC3", "min": [0, 0, 0], "max": [1, 1, 1]}],
        }))
        err = self.run_cli("inspect", draco_bomb, ok=False)
        self.assertIn("vertex/index limit", err.stderr)

        empty_scene = self.directory / "empty-scene.gltf"
        empty_scene.write_text(json.dumps({"asset": {"version": "2.0"}, "scenes": [{"nodes": [0]}], "nodes": [{}]}))
        self.run_cli("inspect", empty_scene)
        err = self.run_cli("render", empty_scene, "--size", 64, "-o", "empty.png", ok=False)
        self.assertIn("renderable bounds", err.stderr)

        bad_env = self.directory / "bad.ktx"
        bad_env.write_bytes(b"not a ktx1 file" * 8)
        err = self.run_cli("render", self.model, "--environment", bad_env, "--size", 64, "-o", "bad-env.png", ok=False)
        self.assertIn("KTX1", err.stderr)

    def test_stl_binary_ascii_and_malformed(self):
        tris = [
            ((0.0, 0.0, 0.0), (1.0, 0.0, 0.0), (0.0, 1.0, 0.0)),
            ((0.0, 0.0, 0.0), (0.0, 0.0, 1.0), (1.0, 0.0, 0.0)),
            ((0.0, 0.0, 0.0), (0.0, 1.0, 0.0), (0.0, 0.0, 1.0)),
            ((1.0, 0.0, 0.0), (0.0, 0.0, 1.0), (0.0, 1.0, 0.0)),
        ]

        def make_binary_stl(header_bytes, triangles):
            header = header_bytes[:80].ljust(80, b"\0")
            body = bytearray(header + struct.pack("<I", len(triangles)))
            for a, b, c in triangles:
                body += struct.pack("<3f3f3f3fH", 0.0, 0.0, 0.0, *a, *b, *c, 0)
            return bytes(body)

        bin_stl = self.directory / "part.stl"
        bin_stl.write_bytes(make_binary_stl(b"binary stl test", tris))
        info = json.loads(self.run_cli("inspect", bin_stl, "--json").stdout)
        self.assertEqual(len(info["nodes"]), 1)
        self.assertTrue(info["nodes"][0]["has_mesh"])
        self.run_cli("render", bin_stl, "--transparent", "--size", 96, "-o", "bin-stl.png")
        with Image.open(self.directory / "bin-stl.png") as shot:
            self.assertGreater(shot.getchannel("A").histogram()[255], 100)

        # Binary STL whose 80-byte header starts with "solid " must still parse as binary.
        solid_hdr_stl = self.directory / "solid-header-binary.stl"
        solid_hdr_stl.write_bytes(make_binary_stl(b"solid tricky_binary_header", tris))
        self.run_cli("render", solid_hdr_stl, "--transparent", "--size", 64, "-o", "solid-bin.png")
        with Image.open(self.directory / "solid-bin.png") as shot:
            self.assertGreater(shot.getchannel("A").histogram()[255], 50)

        # ASCII STL
        ascii_lines = ["solid tetra"]
        for a, b, c in tris:
            ascii_lines += [
                "  facet normal 0 0 0",
                "    outer loop",
                f"      vertex {a[0]} {a[1]} {a[2]}",
                f"      vertex {b[0]} {b[1]} {b[2]}",
                f"      vertex {c[0]} {c[1]} {c[2]}",
                "    endloop",
                "  endfacet",
            ]
        ascii_lines.append("endsolid tetra\n")
        ascii_stl = self.directory / "ascii.stl"
        ascii_stl.write_text("\n".join(ascii_lines))
        self.run_cli("render", ascii_stl, "--transparent", "--size", 96, "-o", "ascii-stl.png")
        with Image.open(self.directory / "ascii-stl.png") as shot:
            self.assertGreater(shot.getchannel("A").histogram()[255], 100)

        # Malformed STLs
        (self.directory / "empty.stl").write_bytes(b"")
        self.run_cli("inspect", self.directory / "empty.stl", ok=False)
        (self.directory / "truncated.stl").write_bytes(bin_stl.read_bytes()[:-10])
        self.run_cli("inspect", self.directory / "truncated.stl", ok=False)
        nan_tris = [((float("nan"), 0.0, 0.0), (1.0, 0.0, 0.0), (0.0, 1.0, 0.0))]
        (self.directory / "nan.stl").write_bytes(make_binary_stl(b"nan", nan_tris))
        self.run_cli("inspect", self.directory / "nan.stl", ok=False)

    def test_obj_mtl_textures_hierarchy_and_security(self):
        obj_dir = self.directory / "obj-scene"
        obj_dir.mkdir()
        Image.new("RGB", (16, 16), (10, 210, 30)).save(obj_dir / "green.png")
        (obj_dir / "materials.mtl").write_text(
            "newmtl GreenTex\nKd 1 1 1\nmap_Kd green.png\n"
            "newmtl RedSolid\nKd 0.85 0.08 0.08\n"
        )
        obj_body = (
            "mtllib materials.mtl\n"
            "o LeftQuad\n"
            "v -1.2 -0.6 0\nv -0.1 -0.6 0\nv -0.1 0.6 0\nv -1.2 0.6 0\n"
            "vt 0 0\nvt 1 0\nvt 1 1\nvt 0 1\n"
            "usemtl GreenTex\n"
            "f 1/1 2/2 3/3 4/4\n"
            "o RightQuad\n"
            "v 0.1 -0.6 0\nv 1.2 -0.6 0\nv 1.2 0.6 0\nv 0.1 0.6 0\n"
            "usemtl RedSolid\n"
            "f 5/1 6/2 7/3 8/4\n"
        )
        model_obj = obj_dir / "scene.obj"
        model_obj.write_text(obj_body)

        info = json.loads(self.run_cli("inspect", model_obj, "--json").stdout)
        self.assertEqual(info["format"], "obj")
        node_names = {n["name"] for n in info["nodes"]}
        self.assertTrue({"LeftQuad", "RightQuad"}.issubset(node_names), node_names)
        # Verify vertex deduplication: two quads = 8 unique vertices (not 12), 4 triangles.
        self.assertEqual(info["stats"]["vertex_count"], 8)
        self.assertEqual(info["stats"]["triangle_count"], 4)
        self.run_cli("render", model_obj, "--view", "front", "--transparent", "--size", 128, "-o", "obj.png")
        with Image.open(self.directory / "obj.png") as shot:
            colors = list(shot.convert("RGB").getdata())
            self.assertGreater(sum(g > 40 and g > r * 1.25 for r, g, _ in colors), 50)
            self.assertGreater(sum(r > 40 and r > g * 1.25 for r, g, _ in colors), 50)

        # Nested .mtl + Windows-style relative backslash texture path inside model dir must work.
        nested_mtl_dir = obj_dir / "sub"
        nested_tex_dir = nested_mtl_dir / "tex"
        nested_tex_dir.mkdir(parents=True)
        Image.new("RGB", (8, 8), (10, 210, 30)).save(nested_tex_dir / "albedo.png")
        (nested_mtl_dir / "nested.mtl").write_text("newmtl Nested\nKd 1 1 1\nmap_Kd tex\\albedo.png\n")
        nested_obj = obj_dir / "nested-mtl.obj"
        nested_obj.write_text("mtllib sub\\nested.mtl\nv 0 0 0\nv 1 0 0\nv 0 1 0\nvt 0 0\nvt 1 0\nvt 0 1\nusemtl Nested\nf 1/1 2/2 3/3\n")
        nested_info = json.loads(self.run_cli("inspect", nested_obj, "--json").stdout)
        self.assertEqual(nested_info["stats"]["texture_count"], 1)

        # Standalone OBJ with missing local .mtl still renders with default material.
        dangling_obj = obj_dir / "standalone.obj"
        dangling_obj.write_text("mtllib missing.mtl\nv 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n")
        self.run_cli("render", dangling_obj, "--size", 64, "-o", "standalone-obj.png")
        self.assertTrue((self.directory / "standalone-obj.png").is_file())

        # Security: reject mtllib and map_Kd path traversal, absolute paths, and symlink escapes.
        secret_mtl = self.directory / "secret.mtl"
        secret_mtl.write_text("newmtl Secret\nKd 0 0 1\n")
        secret_png = self.directory / "secret.png"
        Image.new("RGB", (8, 8), (0, 0, 255)).save(secret_png)
        has_symlinks = True
        try:
            (obj_dir / "escape.mtl").symlink_to(secret_mtl)
            (obj_dir / "escape.png").symlink_to(secret_png)
        except OSError:
            has_symlinks = False

        bad_mtls = ["../secret.mtl", "..\\secret.mtl", str(secret_mtl)]
        if has_symlinks:
            bad_mtls.append("escape.mtl")
        for idx, bad_mtl in enumerate(bad_mtls):
            bad_obj = obj_dir / f"bad-mtl-{idx}.obj"
            bad_obj.write_text(f"mtllib {bad_mtl}\nv 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n")
            self.run_cli("inspect", bad_obj, ok=False)

        bad_texs = ["../secret.png", "..\\secret.png", str(secret_png)]
        if has_symlinks:
            bad_texs.append("escape.png")
        for idx, bad_tex in enumerate(bad_texs):
            mtl_name = f"bad-tex-{idx}.mtl"
            (obj_dir / mtl_name).write_text(f"newmtl Bad\nKd 1 1 1\nmap_Kd {bad_tex}\n")
            bad_obj = obj_dir / f"bad-tex-{idx}.obj"
            bad_obj.write_text(f"mtllib {mtl_name}\nv 0 0 0\nv 1 0 0\nv 0 1 0\nvt 0 0\nvt 1 0\nvt 0 1\nusemtl Bad\nf 1/1 2/2 3/3\n")
            self.run_cli("inspect", bad_obj, ok=False)

    def test_fbx_ascii_and_malformed(self):
        fbx_ascii = """; FBX 7.4.0 project file
FBXHeaderExtension:  {
    FBXHeaderVersion: 1003
    FBXVersion: 7400
}
Definitions:  {
    Version: 100
    Count: 3
    ObjectType: "Model" { Count: 1 }
    ObjectType: "Geometry" { Count: 1 }
    ObjectType: "Material" { Count: 1 }
}
Objects:  {
    Geometry: 1000, "Geometry::TriMesh", "Mesh" {
        Vertices: *9 {
            a: 0,0,0, 1,0,0, 0,1,0
        }
        PolygonVertexIndex: *3 {
            a: 0,1,-3
        }
        GeometryVersion: 124
    }
    Model: 2000, "Model::TriNode", "Mesh" {
        Version: 232
        Properties70:  {
            P: "Lcl Translation", "Lcl Translation", "", "A",0,0,0
        }
    }
    Material: 3000, "Material::Cobalt", "" {
        Version: 102
        ShadingModel: "lambert"
        Properties70:  {
            P: "DiffuseColor", "Color", "", "A",0.1,0.3,0.9
        }
    }
}
Connections:  {
    C: "OO",2000,0
    C: "OO",1000,2000
    C: "OO",3000,2000
}
"""
        fbx_path = self.directory / "tri.fbx"
        fbx_path.write_text(fbx_ascii)
        info = json.loads(self.run_cli("inspect", fbx_path, "--json").stdout)
        self.assertTrue(any(n["name"] == "TriNode" and n["has_mesh"] for n in info["nodes"]), info)
        self.assertTrue(any(m["name"] == "Cobalt" for m in info["materials"]), info)
        self.run_cli("render", fbx_path, "--view", "front", "--transparent", "--size", 96, "-o", "fbx.png")
        with Image.open(self.directory / "fbx.png") as shot:
            self.assertGreater(shot.getchannel("A").histogram()[255], 50)
            colors = list(shot.convert("RGB").getdata())
            self.assertGreater(sum(b > 40 and b > r * 1.4 for r, _, b in colors), 30)

        bad_fbx = self.directory / "garbage.fbx"
        bad_fbx.write_bytes(b"not a valid fbx file" * 8)
        self.run_cli("inspect", bad_fbx, ok=False)

    def test_ply_ascii_binary_vertex_colors_and_malformed(self):
        # ASCII PLY with quad face + uchar vertex colors (green).
        ascii_ply = self.directory / "quad.ply"
        ascii_ply.write_text(
            "ply\n"
            "format ascii 1.0\n"
            "comment frame3d test\n"
            "element vertex 4\n"
            "property float x\nproperty float y\nproperty float z\n"
            "property uchar red\nproperty uchar green\nproperty uchar blue\n"
            "element face 1\n"
            "property list uchar int vertex_indices\n"
            "end_header\n"
            "-1 -1 0 10 220 20\n"
            "1 -1 0 10 220 20\n"
            "1 1 0 10 220 20\n"
            "-1 1 0 10 220 20\n"
            "4 0 1 2 3\n"
        )
        info = json.loads(self.run_cli("inspect", ascii_ply, "--json").stdout)
        self.assertEqual(info["format"], "ply")
        self.assertEqual(info["stats"]["vertex_count"], 4)
        self.assertEqual(info["stats"]["triangle_count"], 2)
        self.assertTrue(info["stats"]["has_vertex_colors"])
        self.assertEqual(info["bounds"]["size"], [2.0, 2.0, 0.0])
        self.run_cli("render", ascii_ply, "--view", "front", "--transparent", "--size", 96, "-o", "ply-ascii.png")
        with Image.open(self.directory / "ply-ascii.png") as shot:
            colors = list(shot.convert("RGB").getdata())
            self.assertGreater(sum(g > 40 and g > r * 1.25 for r, g, _ in colors), 100)

        # Binary little-endian & binary big-endian PLY.
        for fmt, endian, fname in [
            ("binary_little_endian", "<", "tri-le.ply"),
            ("binary_big_endian", ">", "tri-be.ply"),
        ]:
            hdr = (
                f"ply\nformat {fmt} 1.0\n"
                "element vertex 3\nproperty float x\nproperty float y\nproperty float z\n"
                "element face 1\nproperty list uchar int vertex_indices\nend_header\n"
            ).encode("ascii")
            verts = (
                struct.pack(endian + "3f", 0.0, 0.0, 0.0)
                + struct.pack(endian + "3f", 1.0, 0.0, 0.0)
                + struct.pack(endian + "3f", 0.0, 1.0, 0.0)
            )
            face = struct.pack(endian + "B3i", 3, 0, 1, 2)
            p = self.directory / fname
            p.write_bytes(hdr + verts + face)
            binfo = json.loads(self.run_cli("inspect", p, "--json").stdout)
            self.assertEqual(binfo["stats"]["triangle_count"], 1)
            self.run_cli("render", p, "--transparent", "--size", 64, "-o", fname + ".png")
            with Image.open(self.directory / (fname + ".png")) as shot:
                self.assertGreater(shot.getchannel("A").histogram()[255], 50)

        # Point-cloud PLY (vertices without faces) inspects and renders cleanly; zero-vertex, OOB, and truncated PLYs fail.
        no_faces = self.directory / "points.ply"
        no_faces.write_text(
            "ply\nformat ascii 1.0\nelement vertex 4\n"
            "property float x\nproperty float y\nproperty float z\n"
            "property uchar red\nproperty uchar green\nproperty uchar blue\nend_header\n"
            "0 0 0 255 0 0\n1 0 0 0 255 0\n0 1 0 0 0 255\n0 0 1 255 255 0\n"
        )
        pc_info = json.loads(self.run_cli("inspect", no_faces, "--json").stdout)
        self.assertEqual(pc_info["stats"]["vertex_count"], 4)
        self.assertEqual(pc_info["stats"]["triangle_count"], 0)
        self.run_cli("render", no_faces, "--size", 64, "-o", "points.png")
        self.assertTrue((self.directory / "points.png").is_file())

        empty_ply = self.directory / "empty.ply"
        empty_ply.write_text("ply\nformat ascii 1.0\nelement vertex 0\nproperty float x\nproperty float y\nproperty float z\nend_header\n")
        self.run_cli("inspect", empty_ply, ok=False)

        oob_ply = self.directory / "oob.ply"
        oob_ply.write_text("ply\nformat ascii 1.0\nelement vertex 3\nproperty float x\nproperty float y\nproperty float z\nelement face 1\nproperty list uchar int vertex_indices\nend_header\n0 0 0\n1 0 0\n0 1 0\n3 0 1 9\n")
        self.run_cli("inspect", oob_ply, ok=False)

        trunc_ply = self.directory / "trunc.ply"
        trunc_ply.write_bytes((self.directory / "tri-le.ply").read_bytes()[:-6])
        self.run_cli("inspect", trunc_ply, ok=False)

    def test_3mf_multicolor_transform_and_malformed(self):
        model_xml = """<?xml version="1.0" encoding="UTF-8"?>
<model unit="millimeter" xmlns="http://schemas.microsoft.com/3dmanufacturing/core/2015/02">
  <resources>
    <basematerials id="1">
      <base name="Crimson" displaycolor="#E02020FF" />
      <base name="Emerald" displaycolor="#18D830FF" />
    </basematerials>
    <object id="2" name="LeftBlock" type="model" pid="1" pindex="0">
      <mesh>
        <vertices>
          <vertex x="0" y="0" z="0" /><vertex x="1" y="0" z="0" />
          <vertex x="1" y="1" z="0" /><vertex x="0" y="1" z="0" />
          <vertex x="0" y="0" z="1" /><vertex x="1" y="0" z="1" />
          <vertex x="1" y="1" z="1" /><vertex x="0" y="1" z="1" />
        </vertices>
        <triangles>
          <triangle v1="0" v2="2" v3="1" /><triangle v1="0" v2="3" v3="2" />
          <triangle v1="4" v2="5" v3="6" /><triangle v1="4" v2="6" v3="7" />
          <triangle v1="0" v2="1" v3="5" /><triangle v1="0" v2="5" v3="4" />
          <triangle v1="2" v2="3" v3="7" /><triangle v1="2" v2="7" v3="6" />
          <triangle v1="1" v2="2" v3="6" /><triangle v1="1" v2="6" v3="5" />
          <triangle v1="0" v2="4" v3="7" /><triangle v1="0" v2="7" v3="3" />
        </triangles>
      </mesh>
    </object>
    <object id="3" name="RightBlock" type="model" pid="1" pindex="1">
      <mesh>
        <vertices>
          <vertex x="0" y="0" z="0" /><vertex x="1" y="0" z="0" />
          <vertex x="1" y="1" z="0" /><vertex x="0" y="1" z="0" />
          <vertex x="0" y="0" z="1" /><vertex x="1" y="0" z="1" />
          <vertex x="1" y="1" z="1" /><vertex x="0" y="1" z="1" />
        </vertices>
        <triangles>
          <triangle v1="0" v2="2" v3="1" /><triangle v1="0" v2="3" v3="2" />
          <triangle v1="4" v2="5" v3="6" /><triangle v1="4" v2="6" v3="7" />
          <triangle v1="0" v2="1" v3="5" /><triangle v1="0" v2="5" v3="4" />
          <triangle v1="2" v2="3" v3="7" /><triangle v1="2" v2="7" v3="6" />
          <triangle v1="1" v2="2" v3="6" /><triangle v1="1" v2="6" v3="5" />
          <triangle v1="0" v2="4" v3="7" /><triangle v1="0" v2="7" v3="3" />
        </triangles>
      </mesh>
    </object>
  </resources>
  <build>
    <item objectid="2" transform="1 0 0 0 1 0 0 0 1 -1.5 0 0" />
    <item objectid="3" transform="1 0 0 0 1 0 0 0 1 0.5 0 0" />
  </build>
</model>
"""
        path_3mf = self.directory / "dual.3mf"
        with zipfile.ZipFile(path_3mf, "w", compression=zipfile.ZIP_DEFLATED) as zf:
            zf.writestr("3D/3dmodel.model", model_xml)
        info = json.loads(self.run_cli("inspect", path_3mf, "--json").stdout)
        self.assertEqual(info["format"], "3mf")
        self.assertEqual(info["stats"]["triangle_count"], 24)
        self.assertEqual({n["name"] for n in info["nodes"]}, {"LeftBlock", "RightBlock"})
        self.run_cli("render", path_3mf, "--view", "front", "--transparent", "--size", 128, "-o", "dual-3mf.png")
        with Image.open(self.directory / "dual-3mf.png") as shot:
            colors = list(shot.convert("RGB").getdata())
            self.assertGreater(sum(r > 50 and r > g * 1.4 for r, g, _ in colors), 40)
            self.assertGreater(sum(g > 50 and g > r * 1.4 for r, g, _ in colors), 40)

        # Malformed 3MF: non-zip and missing .model
        bad_3mf = self.directory / "garbage.3mf"
        bad_3mf.write_bytes(b"not a zip archive")
        self.run_cli("inspect", bad_3mf, ok=False)
        empty_3mf = self.directory / "empty.3mf"
        with zipfile.ZipFile(empty_3mf, "w") as zf:
            zf.writestr("readme.txt", "no model here")
        self.run_cli("inspect", empty_3mf, ok=False)

    def test_styles_presets_hdri_and_diagnostic_sheets(self):
        # Verify all 23 built-in scene presets + diagnostic styles in one warm batch session
        # (fast, exercises preset loading, and avoids spawning 27 cold Vulkan processes).
        presets = ("gallery", "gallery-dark", "limelight", "drawing", "maquette", "elevation", "surface", "product",
                   "pastel", "dramatic", "editorial", "sculpt", "cad", "backlit", "exploded", "outdoor", "blueprint",
                   "studio-sweep", "neon", "split", "catalog", "museum", "rim")
        batch_jobs = [
            {"id": f"p-{p}", "input": str(self.model), "output": f"preset-{p}.png", "preset": p, "size": 80}
            for p in presets
        ] + [
            {"id": f"s-{st}", "input": str(self.model), "output": f"style-{st}.png", "style": st, "size": 64}
            for st in ("xray", "zebra", "matcap", "depth")
        ]
        bproc = subprocess.run(
            [CLI, "batch", "--device", "auto"],
            cwd=self.directory,
            input="\n".join(json.dumps(j) for j in batch_jobs) + "\n",
            capture_output=True, text=True, timeout=180,
        )
        self.assertEqual(bproc.returncode, 0, bproc.stderr)
        bres = [json.loads(line) for line in bproc.stdout.strip().splitlines()]
        self.assertEqual(len(bres), len(batch_jobs))
        self.assertTrue(all(r["ok"] for r in bres), [r for r in bres if not r["ok"]])
        for j in batch_jobs:
            self.assertTrue((self.directory / j["output"]).is_file(), j["output"])
        with Image.open(self.directory / "preset-gallery.png") as g, Image.open(self.directory / "preset-product.png") as p:
            self.assertIsNotNone(ImageChops.difference(g.convert("RGB"), p.convert("RGB")).getbbox())

        # Bundled UltraHDR environment + axial explode mode
        self.run_cli("render", self.model, "--environment", "photo-studio", "--explode", "0.4",
                     "--explode-mode", "axial", "--size", 64, "-o", "axial-uhdr.png")
        self.assertTrue((self.directory / "axial-uhdr.png").is_file())

        # Turnkey research --data-pack multi-pass export (RGB + depth + normals + part-id + camera.json)
        pack_dir = self.directory / "data-pack"
        self.run_cli("render", self.model, "--preset", "product", "--data-pack", "--size", 64, "--output-dir", pack_dir)
        for fn in ("rgb.png", "depth.png", "normals.png", "part-id.png", "camera.json"):
            self.assertTrue((pack_dir / fn).is_file(), f"missing {fn} in data-pack")
        cam_meta = json.loads((pack_dir / "camera.json").read_text())
        self.assertEqual(len(cam_meta["frames"]), 1)
        self.assertGreater(cam_meta["frames"][0]["camera"]["fx"], 0.0)
        self.assertGreater(cam_meta["frames"][0]["camera"]["depth_far"], cam_meta["frames"][0]["camera"]["depth_near"])
        self.assertGreaterEqual(len(cam_meta["parts"]), 1)
        with Image.open(pack_dir / "depth.png") as dimg:
            dvals = [p[0] for p in dimg.convert("RGB").getdata()]
            nz_dvals = [v for v in dvals if v > 0]
            self.assertGreater(len(nz_dvals), 50, "depth.png should contain rendered object pixels")
            self.assertGreater(max(nz_dvals), 180, f"depth.png near plane too dark (max={max(nz_dvals)})")
            self.assertGreaterEqual(len(set(nz_dvals)), 10, "depth.png should have continuous linear depth gradient")

        # Minimal valid uncompressed OpenEXR (16x8 RGB float32) environment test
        def make_tiny_exr(w=16, h=8):
            out = bytearray(b"\x76\x2f\x31\x01\x02\x00\x00\x00")  # magic + version 2 (single-part scanline)
            def attr(name, typ, val):
                out.extend(name + b"\x00" + typ + b"\x00" + struct.pack("<I", len(val)) + val)
            ch = bytearray()
            for cname in (b"B", b"G", b"R"):
                ch.extend(cname + b"\x00" + struct.pack("<iiii", 2, 0, 1, 1))  # FLOAT=2
            ch.append(0)
            attr(b"channels", b"chlist", bytes(ch))
            attr(b"compression", b"compression", b"\x00")  # NO_COMPRESSION
            attr(b"dataWindow", b"box2i", struct.pack("<iiii", 0, 0, w - 1, h - 1))
            attr(b"displayWindow", b"box2i", struct.pack("<iiii", 0, 0, w - 1, h - 1))
            attr(b"lineOrder", b"lineOrder", b"\x00")
            attr(b"pixelAspectRatio", b"float", struct.pack("<f", 1.0))
            attr(b"screenWindowCenter", b"v2f", struct.pack("<ff", 0.0, 0.0))
            attr(b"screenWindowWidth", b"float", struct.pack("<f", 1.0))
            out.append(0)  # end header
            row_payload = struct.pack(f"<{w*3}f", *([1.2] * (w * 3)))
            table_start = len(out)
            scan_start = table_start + h * 8
            row_stride = 8 + len(row_payload)
            for y in range(h):
                out.extend(struct.pack("<Q", scan_start + y * row_stride))
            for y in range(h):
                out.extend(struct.pack("<ii", y, len(row_payload)))
                out.extend(row_payload)
            return bytes(out)

        exr_path = self.directory / "env.exr"
        exr_path.write_bytes(make_tiny_exr())
        self.run_cli("render", self.model, "--environment", exr_path, "--size", 64, "-o", "from-exr.png")
        self.assertTrue((self.directory / "from-exr.png").is_file())

        # Override style on top of a scene preset
        self.run_cli("render", self.model, "--preset", "gallery", "--style", "toon", "--size", 96, "-o", "override-toon.png")
        with Image.open(self.directory / "preset-gallery.png") as a, Image.open(self.directory / "override-toon.png") as b:
            self.assertIsNotNone(ImageChops.difference(a.convert("RGB"), b.convert("RGB")).getbbox())

        # Transparent shadow-catcher floor
        self.run_cli("render", self.model, "--preset", "pastel", "--transparent", "--size", 96, "-o", "cutout-shadow.png")
        with Image.open(self.directory / "cutout-shadow.png") as shot:
            self.assertEqual(shot.mode, "RGBA")
            self.assertEqual(shot.getchannel("A").getextrema(), (0, 255))

        # 2x2 diagnostic inspect-sheet (pbr, clay, clay-wire, normals) and 6-view ortho-sheet
        res = json.loads(self.run_cli("render", self.model, "--inspect-sheet", "--size", 80, "-o", "inspect.png", "--json").stdout)
        self.assertEqual(res["shots"], 4)
        self.assertTrue((self.directory / "inspect.png").is_file())
        res6 = json.loads(self.run_cli("render", self.model, "--ortho-sheet", "--size", 64, "-o", "ortho6.png", "--json").stdout)
        self.assertEqual(res6["shots"], 6)
        self.assertTrue((self.directory / "ortho6.png").is_file())

        # Raw Radiance .hdr environment file
        w, h = 16, 8
        hdr_header = f"#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y {h} +X {w}\n".encode("ascii")
        # Uncompressed RGBE pixels (neutral studio radiance ~ 1.0)
        hdr_pixels = bytes([128, 128, 128, 129]) * (w * h)
        hdr_path = self.directory / "env.hdr"
        hdr_path.write_bytes(hdr_header + hdr_pixels)
        self.run_cli("render", self.model, "--environment", hdr_path, "--backdrop", "environment", "--size", 64, "-o", "from-hdr.png")
        self.assertTrue((self.directory / "from-hdr.png").is_file())

        # Showcase & explode motion presets
        for m in ("showcase", "explode", "reveal"):
            info = json.loads(self.run_cli("render", self.model, "--motion", m, "--frames", 3, "--size", 48,
                                           "--output-dir", f"motion-{m}", "--json").stdout)
            self.assertEqual(info["shots"], 3)

        # Glossy planar reflection, optional floor texture, smoky backdrop, MSAA/DoF/texture-cap, parts & part-id masks
        floor_tex = self.directory / "floor-tile.png"
        Image.new("RGB", (32, 32), (160, 140, 120)).save(floor_tex)
        self.run_cli("render", self.model, "--preset", "editorial", "--floor", "glossy",
                     "--floor-reflection", "0.5", "--floor-texture", floor_tex,
                     "--backdrop", "smoke", "--msaa", "4", "--dof", "--max-texture-size", "512",
                     "--size", 96, "-o", "stage-polish.png")
        self.assertTrue((self.directory / "stage-polish.png").is_file())

        # Part segmentation (shaded 'parts' + exact zero-bleed 'part-id' mask with JSON legend)
        parts_meta = json.loads(self.run_cli("render", self.model, "--preset", "gallery", "--style", "parts",
                                             "--explode", "0.4", "--size", 96, "-o", "parts.png", "--json").stdout)
        self.assertGreaterEqual(len(parts_meta.get("parts", [])), 1)
        mask_meta = json.loads(self.run_cli("render", self.model, "--style", "part-id",
                                            "--size", 96, "-o", "part-id.png", "--json").stdout)
        self.assertGreaterEqual(len(mask_meta.get("parts", [])), 1)
        expected_colors = {(0, 0, 0)}
        for entry in mask_meta["parts"]:
            hx = entry["color"].lstrip("#")
            expected_colors.add((int(hx[0:2], 16), int(hx[2:4], 16), int(hx[4:6], 16)))
        with Image.open(self.directory / "part-id.png") as mask_img:
            actual_colors = set(mask_img.convert("RGB").getdata())
            self.assertTrue(actual_colors.issubset(expected_colors),
                            f"part-id mask had unexpected blended colors: {actual_colors - expected_colors}")
            self.assertGreater(len(actual_colors), 1)

        err = self.run_cli("render", self.model, "--size", 8193, "-o", "too-big.png", ok=False)
        self.assertIn("8192", err.stderr)

    def test_phase4_cli_flags_and_transparent_preset(self):
        assembly = assembly_fixture(self.directory)

        # --variant by name & --node isolation by name
        self.run_cli("render", assembly, "--transparent", "--size", 96, "-o", "asm-default.png")
        self.run_cli("render", assembly, "--variant", "Emerald", "--transparent", "--size", 96, "-o", "asm-emerald.png")
        self.run_cli("render", assembly, "--node", "LeftPart", "--transparent", "--size", 96, "-o", "asm-left.png")
        with Image.open(self.directory / "asm-default.png") as d_img, \
             Image.open(self.directory / "asm-emerald.png") as e_img, \
             Image.open(self.directory / "asm-left.png") as l_img:
            def mean_rg(im):
                px = [(r, g) for r, g, b, a in im.getdata() if a > 200]
                return sum(r for r, _ in px) / len(px), sum(g for _, g in px) / len(px)
            dr, dg = mean_rg(d_img)
            er, eg = mean_rg(e_img)
            self.assertGreater(dr, dg * 1.25)
            self.assertGreater(eg, er * 1.4)
            self.assertGreater(l_img.getchannel("A").histogram()[255], d_img.getchannel("A").histogram()[255])

        # Explicit camera override + object rotation + background hex + tone-mapper + exposure + webp-quality
        self.run_cli(
            "render", assembly,
            "--camera-pos", "0,0.4,3.2", "--camera-target", "0,0,0", "--fov", "38",
            "--object-rotation", "0,30,0", "--background", "#102030",
            "--tone-mapper", "agx", "--exposure", "0.2", "--no-ssao", "--webp-quality", "90",
            "--size", "96", "-o", "cam-override.webp",
        )
        with Image.open(self.directory / "cam-override.webp") as cam_img:
            self.assertEqual((cam_img.format, cam_img.size), ("WEBP", (96, 96)))
            # Corner pixel should reflect the dark blue-slate background (#102030)
            br, bg, bb = cam_img.convert("RGB").getpixel((2, 2))
            self.assertGreater(bb, br)

        # --padding controls framing margin; bare procedural environment names (studio, dramatic) resolve cleanly.
        self.run_cli("render", self.model, "--transparent", "--size", 80, "--padding", "1.1", "-o", "pad-tight.png")
        self.run_cli("render", self.model, "--transparent", "--size", 80, "--padding", "1.8", "-o", "pad-wide.png")
        with Image.open(self.directory / "pad-tight.png") as pt, Image.open(self.directory / "pad-wide.png") as pw:
            self.assertLess(pw.getchannel("A").histogram()[255], pt.getchannel("A").histogram()[255])

        for env_name in ("studio", "dramatic"):
            self.run_cli("render", self.model, "--environment", env_name, "--size", 64, "-o", f"env-{env_name}.png")
            self.assertTrue((self.directory / f"env-{env_name}.png").is_file())

        # Visible skybox (--backdrop environment) rotates with --env-rotation.
        self.run_cli("render", self.model, "--environment", "photo-studio", "--backdrop", "environment",
                     "--env-rotation", "0", "--size", 64, "-o", "sky0.png")
        self.run_cli("render", self.model, "--environment", "photo-studio", "--backdrop", "environment",
                     "--env-rotation", "90", "--size", 64, "-o", "sky90.png")
        with Image.open(self.directory / "sky0.png") as s0, Image.open(self.directory / "sky90.png") as s90:
            # Top-row background pixels (pure skybox, outside model) must change when rotated by 90 deg.
            diff = ImageChops.difference(s0.crop((0, 0, 64, 10)).convert("RGB"),
                                         s90.crop((0, 0, 64, 10)).convert("RGB"))
            self.assertIsNotNone(diff.getbbox(), "visible skybox did not rotate with --env-rotation")

        # --preset gallery --transparent must stay genuinely transparent (no opaque physical floor slab)
        self.run_cli("render", self.model, "--preset", "gallery", "--transparent", "--size", 80, "-o", "gallery-alpha.png")
        with Image.open(self.directory / "gallery-alpha.png") as g_alpha:
            self.assertEqual(g_alpha.mode, "RGBA")
            self.assertEqual(g_alpha.getpixel((0, 0))[3], 0)
            self.assertEqual(g_alpha.getpixel((79, 79))[3], 0)
            self.assertGreater(g_alpha.getchannel("A").histogram()[255], 100)

    def test_warm_jsonl_batch_mode(self):
        assembly = assembly_fixture(self.directory)
        jobs = [
            {"id": "info-1", "op": "inspect", "input": str(assembly)},
            {"id": 1, "input": str(assembly), "output": "batch-1.png", "size": 64, "transparent": True},
            {"id": 2, "input": str(assembly), "output": "batch-2.webp", "size": [80, 64],
             "variant": "Emerald", "nodes": ["LeftPart"], "transparent": True},
            {"id": "bad-1", "input": str(self.directory / "does-not-exist.glb"), "output": "nope.png"},
            {"id": 3, "input": str(self.model), "output": "batch-3.png", "size": 64,
             "camera": {"position": [2.0, 1.0, 3.0], "target": [0.0, 0.0, 0.0], "fov": 40.0}},
        ]
        stdin_payload = "\n".join(json.dumps(j) for j in jobs) + "\n"
        proc = subprocess.run(
            [CLI, "batch", "--device", "auto"],
            cwd=self.directory,
            input=stdin_payload,
            capture_output=True,
            text=True,
            timeout=60,
        )
        # Mixed batch with one bad job returns exit code 1, yet processes all subsequent valid jobs cleanly.
        self.assertEqual(proc.returncode, 1, proc.stderr)
        lines = [json.loads(line) for line in proc.stdout.strip().splitlines()]
        self.assertEqual(len(lines), 5)
        self.assertEqual((lines[0]["id"], lines[0]["ok"]), ("info-1", True))
        self.assertEqual(lines[0]["info"]["format"], "glb")
        self.assertEqual((lines[1]["id"], lines[1]["ok"]), (1, True))
        self.assertIn(lines[1]["device"], ("cpu", "gpu"))
        self.assertEqual((lines[2]["id"], lines[2]["ok"]), (2, True))
        self.assertEqual((lines[3]["id"], lines[3]["ok"]), ("bad-1", False))
        self.assertIn("error", lines[3])
        self.assertEqual((lines[4]["id"], lines[4]["ok"]), (3, True))
        self.assertTrue((self.directory / "batch-1.png").is_file())
        self.assertTrue((self.directory / "batch-2.webp").is_file())
        self.assertTrue((self.directory / "batch-3.png").is_file())

        # --fail-fast stops right after the failing job
        ff_payload = "\n".join(json.dumps(j) for j in [jobs[3], jobs[4]]) + "\n"
        ff = subprocess.run(
            [CLI, "batch", "--device", "auto", "--fail-fast"],
            cwd=self.directory,
            input=ff_payload,
            capture_output=True,
            text=True,
            timeout=60,
        )
        self.assertEqual(ff.returncode, 1)
        ff_lines = [json.loads(line) for line in ff.stdout.strip().splitlines()]
        self.assertEqual(len(ff_lines), 1)
        self.assertEqual(ff_lines[0]["id"], "bad-1")
        self.assertFalse(ff_lines[0]["ok"])

    def test_jpeg_gif_animations_piping_convert_and_fixes(self):
        # 1. JPEG and GIF single-frame output
        self.run_cli("render", self.model, "--size", 80, "--jpeg-quality", 88, "-o", "shot.jpg")
        with Image.open(self.directory / "shot.jpg") as jpg:
            self.assertEqual((jpg.format, jpg.size), ("JPEG", (80, 80)))
        self.run_cli("render", self.model, "--size", 80, "-o", "shot.gif")
        with Image.open(self.directory / "shot.gif") as gif:
            self.assertEqual((gif.format, gif.size), ("GIF", (80, 80)))

        # 2. Animated WebP and Animated GIF turntables directly to single file
        self.run_cli("render", self.model, "--motion", "turntable", "--frames", 4, "--fps", 12,
                     "--size", 64, "-o", "spin.webp")
        with Image.open(self.directory / "spin.webp") as aw:
            self.assertEqual(aw.format, "WEBP")
            self.assertTrue(getattr(aw, "is_animated", False))
            self.assertEqual(aw.n_frames, 4)

        self.run_cli("render", self.model, "--motion", "turntable", "--frames", 4, "--fps", 12,
                     "--size", 64, "-o", "spin.gif")
        with Image.open(self.directory / "spin.gif") as ag:
            self.assertEqual(ag.format, "GIF")
            self.assertTrue(getattr(ag, "is_animated", False))
            self.assertEqual(ag.n_frames, 4)

        # 3. --format allowed with -o (Linux desktop thumbnailer pattern with arbitrary extension)
        self.run_cli("render", self.model, "--size", 64, "--format", "png", "--force", "-o", "thumb.tmp")
        with Image.open(self.directory / "thumb.tmp") as th:
            self.assertEqual((th.format, th.size), ("PNG", (64, 64)))

        # 4. Stdout binary piping (-o - --format png and --format rgba)
        proc = subprocess.run(
            [CLI, "render", str(self.model), "--size", "48", "--format", "png", "-o", "-"],
            cwd=self.directory, capture_output=True, timeout=60,
        )
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertTrue(proc.stdout.startswith(b"\x89PNG\r\n\x1a\n"))

        raw_proc = subprocess.run(
            [CLI, "render", str(self.model), "--motion", "turntable", "--frames", "2",
             "--size", "32", "--format", "rgba", "-o", "-"],
            cwd=self.directory, capture_output=True, timeout=60,
        )
        self.assertEqual(raw_proc.returncode, 0, raw_proc.stderr)
        self.assertEqual(len(raw_proc.stdout), 2 * 32 * 32 * 4)

        # 5. frame3d convert (STL & glTF+external -> self-contained GLB)
        stl_path = self.directory / "tri.stl"
        stl_path.write_text(
            "solid tri\nfacet normal 0 0 1\n  outer loop\n    vertex 0 0 0\n"
            "    vertex 1 0 0\n    vertex 0 1 0\n  endloop\nendfacet\nendsolid tri\n"
        )
        conv = json.loads(self.run_cli("convert", stl_path, "-o", "tri.glb", "--json").stdout)
        self.assertEqual(conv["output"], "tri.glb")
        self.assertGreater(conv["bytes"], 100)
        self.assertTrue((self.directory / "tri.glb").read_bytes().startswith(b"glTF"))
        conv_info = json.loads(self.run_cli("inspect", self.directory / "tri.glb", "--fast", "--json").stdout)
        self.assertEqual(conv_info["format"], "glb")
        self.assertEqual(conv_info["stats"]["triangle_count"], 1)

        # 6. Inspecting geometry-free single-material glTF reports real library (not synthetic sphere)
        mat_lib = self.directory / "lib.gltf"
        mat_lib.write_text(json.dumps({"asset": {"version": "2.0"}, "materials": [{"name": "PureMat"}]}))
        lib_info = json.loads(self.run_cli("inspect", mat_lib, "--json").stdout)
        self.assertEqual(lib_info["format"], "gltf")
        self.assertEqual(lib_info["stats"]["mesh_count"], 0)
        self.assertEqual(lib_info["materials"], [{"id": 0, "name": "PureMat"}])

        # 7. Custom scene preset JSON file path
        custom_preset = self.directory / "my-studio.json"
        custom_preset.write_text(json.dumps({
            "version": 1,
            "lighting": "neutral",
            "style": {"name": "clay"},
            "orbit": {"azimuth": 45, "elevation": 20},
        }))
        self.run_cli("render", self.model, "--preset", str(custom_preset), "--size", 64, "-o", "custom-preset.png")
        self.assertTrue((self.directory / "custom-preset.png").is_file())

        # 8. --data-pack with --depth-format both (PFM + EXR)
        self.run_cli("render", self.model, "--data-pack", "--depth-format", "both",
                     "--size", 64, "--output-dir", "pack-exr")
        exr_path = self.directory / "pack-exr" / "depth.exr"
        self.assertTrue(exr_path.is_file())
        self.assertEqual(exr_path.read_bytes()[:4], b"\x76\x2f\x31\x01")
        cam_meta = json.loads((self.directory / "pack-exr" / "camera.json").read_text())
        self.assertEqual(cam_meta["frames"][0]["depth_exr"], "depth.exr")
        self.assertEqual(cam_meta["frames"][0]["depth_z"], "depth.pfm")

        # 9. Material folder with WebP + separate metallic + DirectX normal + auto height map
        pbr_dir = self.directory / "pbr-folder"
        pbr_dir.mkdir()
        Image.new("RGB", (16, 16), (220, 180, 60)).save(pbr_dir / "gold_albedo.webp", format="WEBP", lossless=True)
        Image.new("L", (16, 16), 240).save(pbr_dir / "gold_metallic.png")
        Image.new("L", (16, 16), 60).save(pbr_dir / "gold_roughness.png")
        Image.new("RGB", (16, 16), (128, 128, 255)).save(pbr_dir / "gold_nor_dx.png")
        Image.new("L", (16, 16), 128).save(pbr_dir / "gold_disp.png")
        self.run_cli("render", pbr_dir, "--material", "sphere", "--displacement", "0.05",
                     "--size", 64, "-o", "gold-swatch.png")
        self.assertTrue((self.directory / "gold-swatch.png").is_file())

        # 11. USDA & USDZ import + render + convert (when compiled with USDZ support)
        catalog = json.loads(self.run_cli("presets", "--json").stdout)
        if ".usdz" in catalog["input_formats"]:
            usda_text = (
                '#usda 1.0\n(\n    upAxis = "Y"\n)\n'
                'def Mesh "Tri" {\n'
                '    int[] faceVertexCounts = [3]\n'
                '    int[] faceVertexIndices = [0, 1, 2]\n'
                '    point3f[] points = [(0, 0, 0), (1, 0, 0), (0, 1, 0)]\n'
                '    color3f[] primvars:displayColor = [(0.1, 0.85, 0.2)]\n'
                '}\n'
            )
            usda_path = self.directory / "tri.usda"
            usda_path.write_text(usda_text)
            self.run_cli("render", usda_path, "--size", 64, "-o", "usda.png")
            with Image.open(self.directory / "usda.png") as uim:
                self.assertGreater(uim.getchannel("A").histogram()[255], 50)
            usdz_path = self.directory / "tri.usdz"
            # USDZ requires uncompressed ZIP entries with data aligned to 64-byte boundaries.
            with zipfile.ZipFile(usdz_path, "w", compression=zipfile.ZIP_STORED) as zf:
                zi = zipfile.ZipInfo("tri.usda")
                zi.compress_type = zipfile.ZIP_STORED
                pad = (64 - ((30 + len(zi.filename.encode("utf-8"))) % 64)) % 64
                zi.extra = b"\x00" * pad
                zf.writestr(zi, usda_text.encode("utf-8"))
            self.run_cli("render", usdz_path, "--size", 64, "-o", "usdz.png")
            self.run_cli("convert", usdz_path, "-o", "from-usdz.glb")
            self.assertTrue((self.directory / "from-usdz.glb").read_bytes().startswith(b"glTF"))

            # Textured USDZ archive (embedded PNG under 0/albedo.png — regression test for TinyUSDZ memory-asset bug).
            tex_usda = (
                '#usda 1.0\n(\n    upAxis = "Y"\n)\n'
                'def Mesh "Quad" (\n    prepend apiSchemas = ["MaterialBindingAPI"]\n) {\n'
                '    rel material:binding = </Mat>\n'
                '    int[] faceVertexCounts = [4]\n'
                '    int[] faceVertexIndices = [0, 1, 2, 3]\n'
                '    point3f[] points = [(-1, -1, 0), (1, -1, 0), (1, 1, 0), (-1, 1, 0)]\n'
                '    texCoord2f[] primvars:st = [(0, 0), (1, 0), (1, 1), (0, 1)] (\n'
                '        interpolation = "vertex"\n'
                '    )\n'
                '}\n'
                'def Material "Mat" {\n'
                '    token outputs:surface.connect = </Mat/PBR.outputs:surface>\n'
                '    def Shader "PBR" {\n'
                '        uniform token info:id = "UsdPreviewSurface"\n'
                '        color3f inputs:diffuseColor.connect = </Mat/Tex.outputs:rgb>\n'
                '        token outputs:surface\n'
                '    }\n'
                '    def Shader "Tex" {\n'
                '        uniform token info:id = "UsdUVTexture"\n'
                '        asset inputs:file = @./0/albedo.png@\n'
                '        float2 inputs:st.connect = </Mat/ST.outputs:result>\n'
                '        float3 outputs:rgb\n'
                '    }\n'
                '    def Shader "ST" {\n'
                '        uniform token info:id = "UsdPrimvarReader_float2"\n'
                '        token inputs:varname = "st"\n'
                '        float2 outputs:result\n'
                '    }\n'
                '}\n'
            )
            green_buf = io.BytesIO()
            Image.new("RGB", (8, 8), (15, 225, 35)).save(green_buf, format="PNG")
            green_png = green_buf.getvalue()
            tex_usdz = self.directory / "textured.usdz"
            with zipfile.ZipFile(tex_usdz, "w", compression=zipfile.ZIP_STORED) as zf:
                offset = 0
                for ename, edata in [("scene.usda", tex_usda.encode("utf-8")), ("0/albedo.png", green_png)]:
                    zi = zipfile.ZipInfo(ename)
                    zi.compress_type = zipfile.ZIP_STORED
                    pad = (64 - ((offset + 30 + len(ename.encode("utf-8"))) % 64)) % 64
                    zi.extra = b"\x00" * pad
                    zf.writestr(zi, edata)
                    offset += 30 + len(ename.encode("utf-8")) + pad + len(edata)
            tinfo = json.loads(self.run_cli("inspect", tex_usdz, "--json").stdout)
            self.assertEqual(tinfo["stats"]["texture_count"], 1, tinfo)
            self.run_cli("render", tex_usdz, "--view", "front", "--transparent", "--size", 64, "-o", "tex-usdz.png")
            with Image.open(self.directory / "tex-usdz.png") as tuim:
                tcolors = list(tuim.convert("RGB").getdata())
                self.assertGreater(sum(g > 60 and g > r * 1.4 and g > b * 1.4 for r, g, b in tcolors), 80)

            # External EXR texture in USDA (standard uncompressed OpenEXR via TinyEXR).
            exr_dir = self.directory / "usd-exr"
            exr_dir.mkdir(exist_ok=True)
            exr_out = bytearray(b"\x76\x2f\x31\x01\x02\x00\x00\x00")
            def exr_attr(name, typ, val):
                exr_out.extend(name + b"\x00" + typ + b"\x00" + struct.pack("<I", len(val)) + val)
            exr_ch = bytearray()
            for cname in (b"B", b"G", b"R"):
                exr_ch.extend(cname + b"\x00" + struct.pack("<iiii", 2, 0, 1, 1))
            exr_ch.append(0)
            exr_attr(b"channels", b"chlist", bytes(exr_ch))
            exr_attr(b"compression", b"compression", b"\x00")
            exr_attr(b"dataWindow", b"box2i", struct.pack("<iiii", 0, 0, 3, 3))
            exr_attr(b"displayWindow", b"box2i", struct.pack("<iiii", 0, 0, 3, 3))
            exr_attr(b"lineOrder", b"lineOrder", b"\x00")
            exr_attr(b"pixelAspectRatio", b"float", struct.pack("<f", 1.0))
            exr_attr(b"screenWindowCenter", b"v2f", struct.pack("<ff", 0.0, 0.0))
            exr_attr(b"screenWindowWidth", b"float", struct.pack("<f", 1.0))
            exr_out.append(0)
            row_bytes = struct.pack("<12f", *([0.1] * 4 + [0.85] * 4 + [0.1] * 4))
            scan_off = len(exr_out) + 4 * 8
            for ry in range(4):
                exr_out.extend(struct.pack("<Q", scan_off + ry * (8 + len(row_bytes))))
            for ry in range(4):
                exr_out.extend(struct.pack("<ii", ry, len(row_bytes)))
                exr_out.extend(row_bytes)
            (exr_dir / "rough.exr").write_bytes(bytes(exr_out))
            exr_usda = exr_dir / "exr.usda"
            exr_usda.write_text(tex_usda.replace("@./0/albedo.png@", "@rough.exr@"))
            exr_info = json.loads(self.run_cli("inspect", exr_usda, "--json").stdout)
            self.assertEqual(exr_info["stats"]["texture_count"], 1, exr_info)

        # 12. Textured FBX with stale author absolute path falling back safely to local textures/ folder.
        fbx_dir = self.directory / "fbx-tex"
        (fbx_dir / "textures").mkdir(parents=True, exist_ok=True)
        Image.new("RGB", (8, 8), (225, 25, 25)).save(fbx_dir / "textures" / "albedo.png")
        fbx_tex_ascii = """; FBX 7.4.0 project file
FBXHeaderExtension:  {
    FBXHeaderVersion: 1003
    FBXVersion: 7400
}
Definitions:  {
    Version: 100
    Count: 4
    ObjectType: "Model" { Count: 1 }
    ObjectType: "Geometry" { Count: 1 }
    ObjectType: "Material" { Count: 1 }
    ObjectType: "Texture" { Count: 1 }
}
Objects:  {
    Geometry: 1000, "Geometry::QuadMesh", "Mesh" {
        Vertices: *12 {
            a: -1,-1,0, 1,-1,0, 1,1,0, -1,1,0
        }
        PolygonVertexIndex: *4 {
            a: 0,1,2,-4
        }
        LayerElementUV: 0 {
            Version: 101
            MappingInformationType: "ByVertice"
            ReferenceInformationType: "Direct"
            UV: *8 {
                a: 0,0, 1,0, 1,1, 0,1
            }
        }
        Layer: 0 {
            Version: 100
            LayerElement:  {
                Type: "LayerElementUV"
                TypedIndex: 0
            }
        }
    }
    Model: 2000, "Model::QuadNode", "Mesh" {
        Version: 232
    }
    Material: 3000, "Material::Textured", "" {
        Version: 102
        ShadingModel: "lambert"
        Properties70:  {
            P: "DiffuseColor", "Color", "", "A",1,1,1
        }
    }
    Texture: 4000, "Texture::Albedo", "" {
        Type: "TextureVideoClip"
        Version: 202
        TextureName: "Texture::Albedo"
        FileName: "C:\\AuthorMachine\\OldProject\\textures\\albedo.png"
        RelativeFilename: "..\\..\\AuthorMachine\\albedo.png"
    }
}
Connections:  {
    C: "OO",2000,0
    C: "OO",1000,2000
    C: "OO",3000,2000
    C: "OP",4000,3000,"DiffuseColor"
}
"""
        fbx_tex_path = fbx_dir / "quad.fbx"
        fbx_tex_path.write_text(fbx_tex_ascii)
        fbx_info = json.loads(self.run_cli("inspect", fbx_tex_path, "--json").stdout)
        self.assertEqual(fbx_info["stats"]["texture_count"], 1, fbx_info)
        self.run_cli("render", fbx_tex_path, "--view", "front", "--transparent", "--size", 64, "-o", "fbx-tex.png")
        with Image.open(self.directory / "fbx-tex.png") as ftim:
            fcolors = list(ftim.convert("RGB").getdata())
            self.assertGreater(sum(r > 60 and r > g * 1.4 and r > b * 1.4 for r, g, b in fcolors), 80)

    def test_native_http_serve(self):
        import io as _io
        import socket as _socket
        import time as _time
        import urllib.request as _req

        with _socket.socket(_socket.AF_INET, _socket.SOCK_STREAM) as s:
            s.bind(("127.0.0.1", 0))
            port = s.getsockname()[1]

        proc = subprocess.Popen(
            [CLI, "serve", "--host", "127.0.0.1", "--port", str(port), "--cache-mb", "32"],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.PIPE,
        )
        base = f"http://127.0.0.1:{port}"
        try:
            ready = False
            for _ in range(100):
                if proc.poll() is not None:
                    self.fail(f"frame3d serve exited early: {proc.stderr.read().decode(errors='replace')}")
                try:
                    with _req.urlopen(f"{base}/healthz", timeout=1) as r:
                        data = json.loads(r.read())
                        self.assertEqual(data["status"], "ok")
                        ready = True
                        break
                except Exception:
                    _time.sleep(0.05)
            self.assertTrue(ready, "frame3d serve did not become ready in time")

            with _req.urlopen(f"{base}/readyz", timeout=5) as r:
                self.assertEqual(json.loads(r.read())["status"], "ok")

            with _req.urlopen(f"{base}/presets", timeout=5) as r:
                cat = json.loads(r.read())
                self.assertIn("product", cat["presets"])

            glb = self.model.read_bytes()
            # Security & validation: reject path-like presets/environments and unknown formats
            import urllib.error as _uerr
            for bad_qs in [
                "preset=../../etc/passwd&size=64",
                "environment=/etc/passwd&size=64",
                "format=bmp&size=64",
                "clip=999&size=64",
            ]:
                with self.assertRaises(_uerr.HTTPError) as ctx:
                    _req.urlopen(_req.Request(f"{base}/render?filename=model.glb&{bad_qs}", data=glb, method="POST"), timeout=10)
                self.assertEqual(ctx.exception.code, 400, bad_qs)
            r_ins = _req.Request(f"{base}/inspect?filename=model.glb&fast=1", data=glb, method="POST")
            with _req.urlopen(r_ins, timeout=10) as r:
                ins = json.loads(r.read())
                self.assertTrue(ins["ok"])
                self.assertEqual(ins["info"]["format"], "glb")

            r_png = _req.Request(f"{base}/render?filename=model.glb&size=64&format=png&transparent=1&azimuth=0", data=glb, method="POST")
            with _req.urlopen(r_png, timeout=15) as r:
                self.assertEqual(r.headers["Content-Type"], "image/png")
                self.assertIn(r.headers["X-Frame3D-Device"], ("gpu", "cpu"))
                png0 = r.read()
                self.assertTrue(png0.startswith(b"\x89PNG\r\n\x1a\n"))

            r_png180 = _req.Request(f"{base}/render?filename=model.glb&size=64&format=png&transparent=1&azimuth=180", data=glb, method="POST")
            with _req.urlopen(r_png180, timeout=15) as r:
                png180 = r.read()
                self.assertNotEqual(png0, png180, "HTTP azimuth query parameter did not change camera")

            r_webp = _req.Request(f"{base}/render?filename=model.glb&size=64&format=webp&preset=gallery", data=glb, method="POST")
            with _req.urlopen(r_webp, timeout=15) as r:
                self.assertEqual(r.headers["Content-Type"], "image/webp")
                body = r.read()
                self.assertEqual(body[:4], b"RIFF")
                self.assertEqual(body[8:12], b"WEBP")

            r_conv = _req.Request(f"{base}/convert?filename=model.glb", data=glb, method="POST")
            with _req.urlopen(r_conv, timeout=10) as r:
                self.assertEqual(r.headers["Content-Type"], "model/gltf-binary")
                self.assertTrue(r.read().startswith(b"glTF"))

            # ZIP bundle upload
            zbuf = _io.BytesIO()
            with zipfile.ZipFile(zbuf, "w", compression=zipfile.ZIP_DEFLATED) as zf:
                zf.writestr("mesh.glb", glb)
            r_zip = _req.Request(f"{base}/render?filename=bundle.zip&size=64&format=jpg", data=zbuf.getvalue(), method="POST")
            with _req.urlopen(r_zip, timeout=15) as r:
                self.assertEqual(r.headers["Content-Type"], "image/jpeg")
                self.assertEqual(r.read()[:2], b"\xff\xd8")

            # Diagnostic sheet & push-in motion over HTTP
            r_sheet = _req.Request(f"{base}/render?filename=model.glb&size=48&format=png&inspect_sheet=1", data=glb, method="POST")
            with _req.urlopen(r_sheet, timeout=15) as r:
                self.assertEqual(r.headers["Content-Type"], "image/png")
                with Image.open(_io.BytesIO(r.read())) as sim:
                    self.assertGreater(sim.width, 96)
                    self.assertGreater(sim.height, 96)

            r_push = _req.Request(f"{base}/render?filename=model.glb&size=48&format=webp&motion=push-in&frames=3", data=glb, method="POST")
            with _req.urlopen(r_push, timeout=15) as r:
                self.assertEqual(r.headers["Content-Type"], "image/webp")
                with Image.open(_io.BytesIO(r.read())) as aim:
                    self.assertTrue(getattr(aim, "is_animated", False))
                    self.assertEqual(aim.n_frames, 3)

            # Custom backdrop colors, shadow flags, clip time range, and object spin over HTTP
            r_bg = _req.Request(f"{base}/render?filename=model.glb&size=48&format=png&backdrop=vertical&backdrop_colors=10e030,2020f0&shadow_opacity=0.4&shadow_softness=0.1", data=glb, method="POST")
            with _req.urlopen(r_bg, timeout=15) as r:
                with Image.open(_io.BytesIO(r.read())) as bim:
                    top_px = bim.convert("RGB").getpixel((2, 2))
                    bot_px = bim.convert("RGB").getpixel((2, 45))
                    self.assertGreater(top_px[1], top_px[2] + 30)
                    self.assertGreater(bot_px[2], bot_px[1] + 30)

            r_spin = _req.Request(f"{base}/render?filename=model.glb&size=48&format=webp&motion=spin&frames=3&clip=Grow&start_time=0.25&end_time=0.75", data=glb, method="POST")
            with _req.urlopen(r_spin, timeout=15) as r:
                self.assertEqual(r.headers["Content-Type"], "image/webp")
                with Image.open(_io.BytesIO(r.read())) as sim:
                    self.assertTrue(getattr(sim, "is_animated", False))
                    self.assertEqual(sim.n_frames, 3)
        finally:
            proc.terminate()
            try:
                proc.wait(timeout=5)
            except Exception:
                proc.kill()
                proc.wait(timeout=5)

    def test_backdrop_colors_shadow_flags_clip_range_and_spin(self):
        # 1. Custom gradient backdrop colors (--backdrop-colors defaults solid -> radial, or pairs with vertical)
        self.run_cli("render", self.model, "--backdrop", "vertical", "--backdrop-colors", "#10e030,#2020f0",
                     "--size", 64, "-o", "grad-v.png")
        with Image.open(self.directory / "grad-v.png") as im:
            top_px = im.convert("RGB").getpixel((2, 2))
            bot_px = im.convert("RGB").getpixel((2, 61))
            self.assertGreater(top_px[1], top_px[2] + 30, f"expected green top, got {top_px}")
            self.assertGreater(bot_px[2], bot_px[1] + 30, f"expected blue bottom, got {bot_px}")

        self.run_cli("render", self.model, "--backdrop-colors", "#e03030,#101010",
                     "--size", 64, "-o", "grad-r.png")
        with Image.open(self.directory / "grad-r.png") as im:
            rgb = im.convert("RGB")
            corner_px = rgb.getpixel((0, 0))
            inner_px = rgb.getpixel((32, 4))
            self.assertLess(max(corner_px), 120, f"expected dark edge, got {corner_px}")
            self.assertGreater(inner_px[0], corner_px[0] + 40,
                               f"expected brighter red center than corner: inner={inner_px}, corner={corner_px}")

        # 2. Shadow opacity & softness CLI flags
        self.run_cli("render", self.model, "--lighting", "showroom", "--floor", "shadow-catcher",
                     "--transparent", "--shadow-opacity", "0", "--shadow-softness", "0",
                     "--size", 64, "-o", "sh-0.png")
        self.run_cli("render", self.model, "--lighting", "showroom", "--floor", "shadow-catcher",
                     "--transparent", "--shadow-opacity", "0.95", "--shadow-softness", "0.15",
                     "--size", 64, "-o", "sh-1.png")
        self.assertTrue((self.directory / "sh-0.png").is_file() and (self.directory / "sh-1.png").is_file())

        # 3. Animation clip sub-range (--start-time / --end-time)
        self.run_cli("render", self.model, "--clip", "Grow", "--time", "0", "--transparent",
                     "--size", 96, "-o", "grow-t0.png")
        self.run_cli("render", self.model, "--clip", "Grow", "--start-time", "0.5", "--end-time", "0.9",
                     "--frames", 3, "--transparent", "--size", 96, "--output-dir", "grow-sub")
        with Image.open(self.directory / "grow-t0.png") as t0, \
             Image.open(self.directory / "grow-sub/frame-0000.png") as f0, \
             Image.open(self.directory / "grow-sub/frame-0002.png") as f2:
            c0 = t0.getchannel("A").histogram()[255]
            cf0 = f0.getchannel("A").histogram()[255]
            cf2 = f2.getchannel("A").histogram()[255]
            self.assertGreater(cf0, c0, "start-time 0.5 should be larger than t=0")
            self.assertGreater(cf2, cf0, "end-time 0.9 should be larger than start-time 0.5")

        self.run_cli("render", self.model, "--clip", "Grow", "--start-time", "0.8", "--end-time", "0.2",
                     "--frames", 2, "--output-dir", "grow-bad", ok=False)
        self.run_cli("render", self.model, "--start-time", "0.1", "-o", "no-clip.png", ok=False)

        # 4. Object-spin motion (--motion spin) under fixed camera & lights
        self.run_cli("render", self.model, "--motion", "spin", "--frames", 4,
                     "--size", 64, "--output-dir", "spin-obj")
        f_a = (self.directory / "spin-obj/frame-0000.png").read_bytes()
        f_b = (self.directory / "spin-obj/frame-0001.png").read_bytes()
        self.assertNotEqual(f_a, f_b, "spin motion should rotate object between frames")

        # 5. Batch JSONL parity for all 4 features
        jobs = "\n".join(json.dumps(j) for j in [
            {"id": 1, "input": str(self.model), "output": "b-grad.png", "size": 48,
             "backdrop": "vertical", "backdrop_colors": ["#10e030", "#2020f0"],
             "shadow_opacity": 0.5, "shadow_softness": 0.1},
            {"id": 2, "input": str(self.model), "output": "b-spin.webp", "size": 48,
             "motion": "spin", "frames": 3, "clip": "Grow", "start_time": 0.2, "end_time": 0.8},
        ]) + "\n"
        res = subprocess.run([CLI, "batch"], input=jobs, cwd=self.directory, text=True, capture_output=True)
        self.assertEqual(res.returncode, 0, res.stderr)
        lines = [json.loads(ln) for ln in res.stdout.strip().splitlines()]
        self.assertTrue(all(r["ok"] for r in lines), lines)

    def test_release_review_regressions(self):
        import socket as _socket
        import time as _time
        import urllib.error as _uerr
        import urllib.request as _req

        # 1. Multi-frame RGBA to BOTH a single file and stdout (Item 2): two 32x32 frames = 8192 bytes each.
        rgba_file = self.directory / "two-frames.rgba"
        self.run_cli("render", self.model, "--motion", "turntable", "--frames", "2",
                     "--size", "32", "--format", "rgba", "-o", rgba_file)
        file_bytes = rgba_file.read_bytes()
        self.assertEqual(len(file_bytes), 2 * 32 * 32 * 4)
        stdout_proc = subprocess.run(
            [CLI, "render", str(self.model), "--motion", "turntable", "--frames", "2",
             "--size", "32", "--format", "rgba", "-o", "-"],
            cwd=self.directory, capture_output=True, timeout=60,
        )
        self.assertEqual(stdout_proc.returncode, 0, stdout_proc.stderr)
        self.assertEqual(len(stdout_proc.stdout), 8192)
        self.assertEqual(file_bytes, stdout_proc.stdout)

        # 2. CLI animation memory limit check (Item 5).
        low_anim_env = dict(os.environ, FRAME3D_MAX_ANIMATION_MB="1")
        err = self.run_cli("render", self.model, "--motion", "turntable", "--frames", "8",
                           "--size", "512", "-o", "too-big.webp", env=low_anim_env, ok=False)
        self.assertIn("limit", err.stderr.lower())

        # 3. Deterministic node isolation & part-id for unnamed siblings with identical transforms (Item 7).
        def make_mirrored_siblings(named: bool, fname: str):
            left_pts = [(-1.0, -0.4, 0.0), (-0.2, -0.4, 0.0), (-0.9, 0.8, 0.0)]
            right_pts = [(0.2, -0.4, 0.0), (1.0, -0.4, 0.0), (0.9, 0.2, 0.0)]
            b0 = struct.pack("<9f", *(c for p in left_pts for c in p))
            b1 = struct.pack("<9f", *(c for p in right_pts for c in p))
            blob = b0 + b1
            doc = {
                "asset": {"version": "2.0"},
                "scene": 0,
                "scenes": [{"nodes": [0, 1]}],
                "nodes": [
                    {"mesh": 0, **({"name": "LeftWedge"} if named else {})},
                    {"mesh": 1, **({"name": "RightWedge"} if named else {})},
                ],
                "meshes": [
                    {"primitives": [{"attributes": {"POSITION": 0}, "material": 0}]},
                    {"primitives": [{"attributes": {"POSITION": 1}, "material": 0}]},
                ],
                "materials": [{"doubleSided": True, "pbrMetallicRoughness": {"baseColorFactor": [0.8, 0.5, 0.2, 1]}}],
                "buffers": [{"byteLength": len(blob)}],
                "bufferViews": [
                    {"buffer": 0, "byteOffset": 0, "byteLength": len(b0)},
                    {"buffer": 0, "byteOffset": len(b0), "byteLength": len(b1)},
                ],
                "accessors": [
                    {"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3",
                     "min": [-1.0, -0.4, 0.0], "max": [-0.2, 0.8, 0.0]},
                    {"bufferView": 1, "componentType": 5126, "count": 3, "type": "VEC3",
                     "min": [0.2, -0.4, 0.0], "max": [1.0, 0.2, 0.0]},
                ],
            }
            manifest = json.dumps(doc, separators=(",", ":")).encode()
            manifest += b" " * (-len(manifest) % 4)
            p = self.directory / fname
            p.write_bytes(
                struct.pack("<4sII", b"glTF", 2, 28 + len(manifest) + len(blob))
                + struct.pack("<I4s", len(manifest), b"JSON") + manifest
                + struct.pack("<I4s", len(blob), b"BIN\0") + blob
            )
            return p

        ctrl_glb = make_mirrored_siblings(True, "siblings-named.glb")
        unnamed_glb = make_mirrored_siblings(False, "siblings-unnamed.glb")
        self.run_cli("render", ctrl_glb, "--node-index", "0", "--view", "front", "--size", "64", "-o", "ctrl-n0.png")
        ctrl_n0 = (self.directory / "ctrl-n0.png").read_bytes()
        for run_i in range(4):
            out_p = self.directory / f"unnamed-n0-{run_i}.png"
            self.run_cli("render", unnamed_glb, "--node-index", "0", "--view", "front", "--size", "64", "-o", out_p)
            self.assertEqual(out_p.read_bytes(), ctrl_n0, f"unnamed sibling --node-index 0 diverged on cold run {run_i}")

        # 4. Rigid large-translation animation stays completely inside frame (Item 8).
        slide_dir = self.directory / "far-slide"
        slide_dir.mkdir()
        far_gltf = fixture(slide_dir, external=True)
        far_bin = slide_dir / "mesh data.bin"
        bin_data = bytearray(far_bin.read_bytes())
        far_doc = json.loads(far_gltf.read_text())
        # Replace Slide translation output accessor (accessor 3: [0,0,0] -> [3.0,0,0])
        t_acc = far_doc["accessors"][3]
        t_bv = far_doc["bufferViews"][t_acc["bufferView"]]
        off = t_bv["byteOffset"]
        bin_data[off:off + 24] = struct.pack("<6f", 0.0, 0.0, 0.0, 3.0, 0.0, 0.0)
        far_bin.write_bytes(bin_data)
        self.run_cli("render", far_gltf, "--clip", "Slide", "--frames", "3",
                     "--transparent", "--size", "96", "--output-dir", "far-slide-out")
        for fi in range(3):
            with Image.open(self.directory / f"far-slide-out/frame-{fi:04d}.png") as im:
                opaque = im.getchannel("A").histogram()[255]
                self.assertGreater(opaque, 100, f"rigid Slide frame {fi} left the frame (opaque={opaque})")

        # 5. 3MF & USD physical scale converted to meters (Item 9).
        for unit, expected_width in [("millimeter", 0.001), ("meter", 1.0), ("inch", 0.0254)]:
            xml = (
                '<?xml version="1.0" encoding="UTF-8"?>'
                f'<model unit="{unit}" xmlns="http://schemas.microsoft.com/3dmanufacturing/core/2015/02">'
                '<resources><object id="1" type="model"><mesh>'
                '<vertices><vertex x="0" y="0" z="0"/><vertex x="1" y="0" z="0"/><vertex x="0" y="1" z="0"/></vertices>'
                '<triangles><triangle v1="0" v2="1" v3="2"/></triangles>'
                '</mesh></object></resources>'
                '<build><item objectid="1"/></build></model>'
            )
            p3mf = self.directory / f"unit-{unit}.3mf"
            with zipfile.ZipFile(p3mf, "w", compression=zipfile.ZIP_DEFLATED) as zf:
                zf.writestr("3D/3dmodel.model", xml)
            pglb = self.directory / f"unit-{unit}.glb"
            self.run_cli("convert", p3mf, "-o", pglb)
            reopened = json.loads(self.run_cli("inspect", pglb, "--json").stdout)
            self.assertAlmostEqual(reopened["bounds"]["size"][0], expected_width, places=5, msg=unit)

        catalog = json.loads(self.run_cli("presets", "--json").stdout)
        if ".usdz" in catalog["input_formats"]:
            for mpu in (1.0, 0.01):
                usda = (
                    f'#usda 1.0\n(\n    upAxis = "Y"\n    metersPerUnit = {mpu}\n)\n'
                    'def Mesh "Tri" {\n'
                    '    int[] faceVertexCounts = [3]\n'
                    '    int[] faceVertexIndices = [0, 1, 2]\n'
                    '    point3f[] points = [(0, 0, 0), (1, 0, 0), (0, 1, 0)]\n'
                    '}\n'
                )
                up = self.directory / f"mpu-{mpu}.usda"
                up.write_text(usda)
                uglb = self.directory / f"mpu-{mpu}.glb"
                self.run_cli("convert", up, "-o", uglb)
                uinfo = json.loads(self.run_cli("inspect", uglb, "--json").stdout)
                self.assertAlmostEqual(uinfo["bounds"]["size"][0], mpu, places=5, msg=f"mpu={mpu}")

        # 6. Child-first deep glTF hierarchy rejected identically to parent-first (Item 11).
        child_first_nodes = [{}] + [{"children": [i]} for i in range(520)]
        deep_cf = self.directory / "deep-child-first.gltf"
        deep_cf.write_text(json.dumps({
            "asset": {"version": "2.0"},
            "scenes": [{"nodes": [520]}],
            "nodes": child_first_nodes,
        }))
        err = self.run_cli("inspect", deep_cf, ok=False)
        self.assertIn("depth", err.stderr)

        # 7. 3MF exponential component bomb rejected cleanly (Item 11).
        bomb_xml = ['<?xml version="1.0" encoding="UTF-8"?>',
                    '<model unit="millimeter" xmlns="http://schemas.microsoft.com/3dmanufacturing/core/2015/02"><resources>',
                    '<object id="1" type="model"><mesh><vertices><vertex x="0" y="0" z="0"/><vertex x="1" y="0" z="0"/><vertex x="0" y="1" z="0"/></vertices>'
                    '<triangles><triangle v1="0" v2="1" v3="2"/></triangles></mesh></object>']
        for lv in range(2, 22):
            bomb_xml.append(f'<object id="{lv}" type="model"><components>'
                            f'<component objectid="{lv - 1}"/><component objectid="{lv - 1}"/>'
                            f'</components></object>')
        bomb_xml.append('</resources><build><item objectid="21"/></build></model>')
        bomb_3mf = self.directory / "bomb.3mf"
        with zipfile.ZipFile(bomb_3mf, "w", compression=zipfile.ZIP_DEFLATED) as zf:
            zf.writestr("3D/3dmodel.model", "".join(bomb_xml))
        err = self.run_cli("inspect", bomb_3mf, ok=False)
        self.assertIn("limit", err.stderr.lower())

        # 8. Repacking multi-buffer EXT_meshopt_compression glTF remaps buffer & preserves fallback (Item 10).
        mopt_dir = self.directory / "meshopt"
        mopt_dir.mkdir()
        (mopt_dir / "comp.bin").write_bytes(b"\x11\x22\x33\x44" * 4)
        mopt_gltf = mopt_dir / "scene.gltf"
        mopt_gltf.write_text(json.dumps({
            "asset": {"version": "2.0"},
            "extensionsUsed": ["EXT_meshopt_compression"],
            "buffers": [
                {"byteLength": 64, "extensions": {"EXT_meshopt_compression": {"fallback": True}}},
                {"byteLength": 16, "uri": "comp.bin"},
            ],
            "bufferViews": [{
                "buffer": 0, "byteOffset": 0, "byteLength": 64,
                "extensions": {"EXT_meshopt_compression": {
                    "buffer": 1, "byteOffset": 0, "byteLength": 16, "byteStride": 16, "count": 4, "mode": "ATTRIBUTES"
                }},
            }],
        }))
        mopt_glb = self.directory / "meshopt-out.glb"
        self.run_cli("convert", mopt_gltf, "-o", mopt_glb)
        raw_mopt = mopt_glb.read_bytes()
        self.assertTrue(raw_mopt.startswith(b"glTF"))
        json_len = struct.unpack_from("<I", raw_mopt, 12)[0]
        mopt_out_doc = json.loads(raw_mopt[20:20 + json_len].decode("utf-8"))
        # Buffer 0 is real GLB BIN, buffer 1 is preserved fallback; compressed ext points to buffer 0.
        self.assertEqual(len(mopt_out_doc["buffers"]), 2)
        self.assertTrue(mopt_out_doc["buffers"][1]["extensions"]["EXT_meshopt_compression"]["fallback"])
        bv0 = mopt_out_doc["bufferViews"][0]
        self.assertEqual(bv0["buffer"], 1)
        self.assertEqual(bv0["extensions"]["EXT_meshopt_compression"]["buffer"], 0)
        self.assertEqual(bv0["extensions"]["EXT_meshopt_compression"]["byteOffset"], 0)

        # 9. Batch external dependency invalidation & stdout rejection (Items 12 & 13).
        dep_dir = self.directory / "dep-cache"
        dep_dir.mkdir()
        dep_gltf = fixture(dep_dir, external=True)
        batch_proc = subprocess.Popen(
            [CLI, "batch", "--device", "auto"],
            cwd=self.directory,
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
        )
        try:
            def batch_send(obj):
                batch_proc.stdin.write(json.dumps(obj) + "\n")
                batch_proc.stdin.flush()
                line = batch_proc.stdout.readline()
                if not line:
                    self.fail(f"batch worker closed unexpectedly: {batch_proc.stderr.read()}")
                return json.loads(line)

            # Reject stdout '-' for both render and convert without corrupting JSONL stream.
            r_bad1 = batch_send({"id": "std-r", "op": "render", "input": str(self.model), "output": "-"})
            self.assertFalse(r_bad1["ok"])
            r_bad2 = batch_send({"id": "std-c", "op": "convert", "input": str(self.model), "output": "-"})
            self.assertFalse(r_bad2["ok"])
            r_bad3 = batch_send({"id": "sheet-dir", "op": "render", "input": str(self.model),
                                 "output_dir": "sheet-bad", "contact_sheet": True})
            self.assertFalse(r_bad3["ok"])

            # Convert glTF, replace ONLY external PNG, convert again -> GLB bytes MUST differ!
            r_c1 = batch_send({"id": "c1", "op": "convert", "input": str(dep_gltf), "output": "dep1.glb", "force": True})
            self.assertTrue(r_c1["ok"], r_c1)
            glb1 = (self.directory / "dep1.glb").read_bytes()
            Image.new("RGB", (4, 4), (255, 10, 10)).save(dep_dir / "surface image.png")
            r_c2 = batch_send({"id": "c2", "op": "convert", "input": str(dep_gltf), "output": "dep2.glb", "force": True})
            self.assertTrue(r_c2["ok"], r_c2)
            glb2 = (self.directory / "dep2.glb").read_bytes()
            self.assertNotEqual(glb1, glb2, "batch AssetCache reused stale external PNG")
        finally:
            batch_proc.stdin.close()
            batch_proc.wait(timeout=15)

        # 10. WebP normal map displacement works without JSON 'source' error (Item 17).
        webp_norm_dir = self.directory / "webp-normal-disp"
        webp_norm_dir.mkdir()
        Image.new("RGB", (16, 16), (200, 160, 120)).save(webp_norm_dir / "stone_basecolor.png")
        Image.new("RGB", (16, 16), (128, 128, 255)).save(webp_norm_dir / "stone_normal.webp", format="WEBP", lossless=True)
        self.run_cli("render", webp_norm_dir, "--material", "table", "--displacement", "0.1",
                     "--size", "64", "-o", "webp-norm-table.png")
        self.assertTrue((self.directory / "webp-norm-table.png").is_file())

        # 11. HTTP parity, budget, format detection, raw /inspect, and mid-upload shutdown (Items 4, 5, 15).
        with _socket.socket(_socket.AF_INET, _socket.SOCK_STREAM) as s:
            s.bind(("127.0.0.1", 0))
            port = s.getsockname()[1]

        srv = subprocess.Popen(
            [CLI, "serve", "--host", "127.0.0.1", "--port", str(port), "--max-render-mb", "1"],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.PIPE,
        )
        base = f"http://127.0.0.1:{port}"
        try:
            for _ in range(100):
                try:
                    with _req.urlopen(f"{base}/healthz", timeout=1) as r:
                        if r.status == 200:
                            break
                except Exception:
                    _time.sleep(0.05)

            asm = assembly_fixture(self.directory)
            asm_bytes = asm.read_bytes()
            # Preset exploded applies preset's explode + explode_mode (matches CLI, not zero explosion).
            r_exp = _req.Request(f"{base}/render?filename=asm.glb&preset=exploded&size=64&format=png", data=asm_bytes, method="POST")
            r_zero = _req.Request(f"{base}/render?filename=asm.glb&preset=exploded&explode=0&size=64&format=png", data=asm_bytes, method="POST")
            with _req.urlopen(r_exp, timeout=15) as a, _req.urlopen(r_zero, timeout=15) as b:
                self.assertNotEqual(a.read(), b.read(), "HTTP preset=exploded dropped explode amount")

            # Pixel budget enforced before queueing (1 MB limit rejects 512x512x4x4 = 4 MB).
            with self.assertRaises(_uerr.HTTPError) as ctx:
                _req.urlopen(_req.Request(f"{base}/render?filename=asm.glb&size=512&motion=turntable&frames=4&format=webp",
                                          data=asm_bytes, method="POST"), timeout=10)
            self.assertEqual(ctx.exception.code, 400)

            # Reject multi-frame PNG and frames>1 without motion/clip.
            with self.assertRaises(_uerr.HTTPError) as ctx:
                _req.urlopen(_req.Request(f"{base}/render?filename=asm.glb&size=32&motion=turntable&frames=3&format=png",
                                          data=asm_bytes, method="POST"), timeout=10)
            self.assertEqual(ctx.exception.code, 400)
            with self.assertRaises(_uerr.HTTPError) as ctx:
                _req.urlopen(_req.Request(f"{base}/render?filename=asm.glb&size=32&frames=3&format=webp",
                                          data=asm_bytes, method="POST"), timeout=10)
            self.assertEqual(ctx.exception.code, 400)

            # Raw binary STL without filename query parameter is detected as STL (not GLB).
            bin_stl_bytes = b"\0" * 80 + struct.pack("<I", 1) + struct.pack("<3f3f3f3fH", 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0)
            with _req.urlopen(_req.Request(f"{base}/inspect", data=bin_stl_bytes, method="POST"), timeout=10) as r:
                stl_meta = json.loads(r.read())
                self.assertEqual(stl_meta["info"]["format"], "stl")
                self.assertEqual(stl_meta["info"]["stats"]["triangle_count"], 1)

            # Raw /inspect on geometry-free material library reports 0 triangles (not synthetic sphere).
            mat_lib_bytes = json.dumps({"asset": {"version": "2.0"}, "materials": [{"name": "Bare"}]}).encode()
            with _req.urlopen(_req.Request(f"{base}/inspect?filename=lib.gltf", data=mat_lib_bytes, method="POST"), timeout=10) as r:
                ml_meta = json.loads(r.read())
                self.assertEqual(ml_meta["info"]["stats"]["triangle_count"], 0)
                self.assertEqual(ml_meta["info"]["stats"]["mesh_count"], 0)

            # Shutdown cleanly while a client is stalled mid-upload (Item 4).
            stalled = _socket.create_connection(("127.0.0.1", port), timeout=5)
            stalled.sendall(b"POST /render?size=32 HTTP/1.1\r\nHost: localhost\r\nContent-Length: 100000\r\n\r\npartial")
            _time.sleep(0.1)
            srv.terminate()
            rc = srv.wait(timeout=5)
            stalled.close()
            self.assertEqual(rc, 0)
        finally:
            if srv.poll() is None:
                srv.kill()
                srv.wait(timeout=5)
            if srv.stderr:
                srv.stderr.close()

    def test_followup_review_regressions(self):
        import concurrent.futures as _cf
        import io as _io
        import shutil as _shutil
        import socket as _socket
        import stat as _stat
        import time as _time
        import urllib.error as _uerr
        import urllib.request as _req

        # 1. Missing ffmpeg & early-exiting ffmpeg never kill `frame3d batch` via SIGPIPE (Follow-up Item 4).
        if os.name != "nt":
            # 1a. Missing ffmpeg on PATH
            no_ffmpeg_env = dict(os.environ, PATH="")
            with subprocess.Popen(
                [CLI, "batch"], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                cwd=self.directory, text=True, env=no_ffmpeg_env,
            ) as proc:
                try:
                    proc.stdin.write(json.dumps({
                        "id": "mp4-missing", "op": "render", "input": str(self.model),
                        "output": "missing-ffmpeg.mp4", "motion": "turntable", "frames": 2, "size": 64,
                    }) + "\n")
                    proc.stdin.write(json.dumps({
                        "id": "after-missing", "op": "inspect", "input": str(self.model),
                    }) + "\n")
                    proc.stdin.flush()
                    l1 = proc.stdout.readline()
                    l2 = proc.stdout.readline()
                    if not l1 or not l2:
                        self.fail(f"batch exited early with missing ffmpeg: l1={l1!r} l2={l2!r} stderr={proc.stderr.read()}")
                    r1, r2 = json.loads(l1), json.loads(l2)
                    self.assertFalse(r1["ok"], r1)
                    self.assertIn("ffmpeg", r1.get("error", "").lower())
                    self.assertTrue(r2["ok"], r2)
                finally:
                    proc.stdin.close()
                    proc.wait(timeout=15)

            # 1b. Early-exiting fake ffmpeg triggers EPIPE during write_frame without killing batch
            fake_bin = self.directory / "fake-ffmpeg-bin"
            fake_bin.mkdir()
            fake_ff = fake_bin / "ffmpeg"
            fake_ff.write_text("#!/bin/sh\nexit 1\n")
            fake_ff.chmod(fake_ff.stat().st_mode | _stat.S_IXUSR | _stat.S_IXGRP | _stat.S_IXOTH)
            fake_env = dict(os.environ, PATH=str(fake_bin) + ":" + os.environ.get("PATH", ""))
            with subprocess.Popen(
                [CLI, "batch"], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                cwd=self.directory, text=True, env=fake_env,
            ) as proc:
                try:
                    proc.stdin.write(json.dumps({
                        "id": "mp4-epipe", "op": "render", "input": str(self.model),
                        "output": "epipe-ffmpeg.mp4", "motion": "turntable", "frames": 4, "size": 256,
                    }) + "\n")
                    proc.stdin.write(json.dumps({
                        "id": "after-epipe", "op": "inspect", "input": str(self.model),
                    }) + "\n")
                    proc.stdin.flush()
                    l1 = proc.stdout.readline()
                    l2 = proc.stdout.readline()
                    if not l1 or not l2:
                        self.fail(f"batch killed by SIGPIPE on early-exiting ffmpeg: l1={l1!r} l2={l2!r} stderr={proc.stderr.read()}")
                    r1, r2 = json.loads(l1), json.loads(l2)
                    self.assertFalse(r1["ok"], r1)
                    self.assertIn("ffmpeg", r1.get("error", "").lower())
                    self.assertTrue(r2["ok"], r2)
                finally:
                    proc.stdin.close()
                    proc.wait(timeout=15)

        # 2. Fast midpoint movement spike in animation stays completely framed across all 25 frames,
        #    partial sub-range, and single-frame point-in-time renders (Follow-up Item 5).
        spike_dir = self.directory / "midpoint-spike"
        spike_dir.mkdir()
        pos_bytes = struct.pack("<9f", -0.25, -0.25, 0.0, 0.25, -0.25, 0.0, 0.0, 0.25, 0.0)
        key_times = struct.pack("<5f", 0.0, 0.49, 0.50, 0.51, 1.0)
        key_trans = struct.pack("<15f", 0, 0, 0,  0, 0, 0,  3.0, 0, 0,  0, 0, 0,  0, 0, 0)
        blob = pos_bytes + key_times + key_trans
        (spike_dir / "spike.bin").write_bytes(blob)
        spike_doc = {
            "asset": {"version": "2.0"},
            "scene": 0,
            "scenes": [{"nodes": [0]}],
            "nodes": [{"name": "Wedge", "mesh": 0}],
            "meshes": [{"primitives": [{"attributes": {"POSITION": 0}}]}],
            "buffers": [{"uri": "spike.bin", "byteLength": len(blob)}],
            "bufferViews": [
                {"buffer": 0, "byteOffset": 0, "byteLength": len(pos_bytes)},
                {"buffer": 0, "byteOffset": len(pos_bytes), "byteLength": len(key_times)},
                {"buffer": 0, "byteOffset": len(pos_bytes) + len(key_times), "byteLength": len(key_trans)},
            ],
            "accessors": [
                {"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3",
                 "min": [-0.25, -0.25, 0.0], "max": [0.25, 0.25, 0.0]},
                {"bufferView": 1, "componentType": 5126, "count": 5, "type": "SCALAR",
                 "min": [0.0], "max": [1.0]},
                {"bufferView": 2, "componentType": 5126, "count": 5, "type": "VEC3"},
            ],
            "animations": [{
                "name": "Slide",
                "samplers": [{"input": 1, "interpolation": "LINEAR", "output": 2}],
                "channels": [{"sampler": 0, "target": {"node": 0, "path": "translation"}}],
            }],
        }
        spike_gltf = spike_dir / "spike.gltf"
        spike_gltf.write_text(json.dumps(spike_doc))
        self.run_cli("render", spike_gltf, "--style", "silhouette", "--transparent", "--size", "96",
                     "--clip", "Slide", "--frames", "25", "--output-dir", "spike-frames")
        for fi in range(25):
            with Image.open(self.directory / f"spike-frames/frame-{fi:04d}.png") as im:
                bbox = im.getchannel("A").getbbox()
                self.assertIsNotNone(bbox, f"midpoint spike frame {fi} was empty")
                self.assertGreater(bbox[0], 0, f"frame {fi} clipped left edge: {bbox}")
                self.assertGreater(bbox[1], 0, f"frame {fi} clipped top edge: {bbox}")
                self.assertLess(bbox[2], 96, f"frame {fi} clipped right edge: {bbox}")
                self.assertLess(bbox[3], 96, f"frame {fi} clipped bottom edge: {bbox}")
        # Single-frame render at midpoint t=0.5 matches frame 12 of the 25-frame sequence (locked camera)
        self.run_cli("render", spike_gltf, "--style", "silhouette", "--transparent", "--size", "96",
                     "--clip", "Slide", "--time", "0.5", "-o", "spike-t05.png")
        with Image.open(self.directory / "spike-t05.png") as single_im, \
             Image.open(self.directory / "spike-frames/frame-0012.png") as seq_im:
            self.assertEqual(single_im.getchannel("A").getbbox(), seq_im.getchannel("A").getbbox())
        # Partial animation sub-range around the spike stays framed
        self.run_cli("render", spike_gltf, "--style", "silhouette", "--transparent", "--size", "96",
                     "--clip", "Slide", "--start-time", "0.45", "--end-time", "0.55", "--frames", "5",
                     "--output-dir", "spike-partial")
        for fi in range(5):
            with Image.open(self.directory / f"spike-partial/frame-{fi:04d}.png") as im:
                bbox = im.getchannel("A").getbbox()
                self.assertIsNotNone(bbox, f"partial spike frame {fi} was empty")
                self.assertGreater(bbox[0], 0)
                self.assertLess(bbox[2], 96)

        # 3. Real decodable EXT_meshopt_compression glTF->GLB conversion & render with BOTH
        #    marked fallback:true and unmarked URI-less fallback buffer (Follow-up Item 6).
        meshopt_bytes = bytes.fromhex(
            "a0010c00000066010c00000068010c00000097013c000000ff7d010c00000066010c00000066010c00000066"
            "010c000000ff000000000000000000000000000000000000000000000000cdcc4cbf9a9919bf00000000"
        )
        rendered_bboxes = []
        for tag, mark_fallback in [("marked", True), ("unmarked", False)]:
            mdir = self.directory / f"meshopt-real-{tag}"
            mdir.mkdir()
            (mdir / "comp.bin").write_bytes(meshopt_bytes)
            fb_buf = {"byteLength": 36}
            if mark_fallback:
                fb_buf["extensions"] = {"EXT_meshopt_compression": {"fallback": True}}
            mdoc = {
                "asset": {"version": "2.0"},
                "extensionsUsed": ["EXT_meshopt_compression"],
                "extensionsRequired": ["EXT_meshopt_compression"],
                "buffers": [
                    {"uri": "comp.bin", "byteLength": len(meshopt_bytes)},
                    fb_buf,
                ],
                "bufferViews": [{
                    "buffer": 1, "byteOffset": 0, "byteLength": 36, "byteStride": 12,
                    "extensions": {"EXT_meshopt_compression": {
                        "buffer": 0, "byteOffset": 0, "byteLength": len(meshopt_bytes),
                        "byteStride": 12, "count": 3, "mode": "ATTRIBUTES", "filter": "NONE",
                    }},
                }],
                "accessors": [{
                    "bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3",
                    "min": [-0.8, -0.6, 0.0], "max": [0.8, 0.8, 0.0],
                }],
                "meshes": [{"primitives": [{"attributes": {"POSITION": 0}}]}],
                "nodes": [{"mesh": 0}],
                "scenes": [{"nodes": [0]}],
                "scene": 0,
            }
            mgltf = mdir / "meshopt.gltf"
            mgltf.write_text(json.dumps(mdoc))
            mglb = self.directory / f"meshopt-real-{tag}.glb"
            self.run_cli("convert", mgltf, "-o", mglb)
            mpng = self.directory / f"meshopt-real-{tag}.png"
            self.run_cli("render", mglb, "--style", "silhouette", "--transparent", "--size", "64", "-o", mpng)
            with Image.open(mpng) as im:
                bbox = im.getchannel("A").getbbox()
                self.assertIsNotNone(bbox, f"converted meshopt ({tag}) rendered empty")
                rendered_bboxes.append(bbox)
        self.assertEqual(rendered_bboxes[0], rendered_bboxes[1])

        # Ordinary missing-URI buffer (not a meshopt fallback) must still be rejected.
        bad_uri_gltf = self.directory / "missing-uri.gltf"
        bad_uri_gltf.write_text(json.dumps({
            "asset": {"version": "2.0"},
            "buffers": [{"byteLength": 36}],
            "bufferViews": [{"buffer": 0, "byteOffset": 0, "byteLength": 36}],
            "accessors": [{"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3"}],
            "meshes": [{"primitives": [{"attributes": {"POSITION": 0}}]}],
            "nodes": [{"mesh": 0}], "scenes": [{"nodes": [0]}], "scene": 0,
        }))
        self.run_cli("convert", bad_uri_gltf, "-o", "missing-uri.glb", ok=False)

        # 4. 3MF missing component references and empty shared-subassembly DAG bomb (Follow-up Item 8).
        missing_ref_xml = (
            '<?xml version="1.0" encoding="UTF-8"?>'
            '<model unit="millimeter" xmlns="http://schemas.microsoft.com/3dmanufacturing/core/2015/02">'
            '<resources>'
            '<object id="1" type="model"><mesh>'
            '<vertices><vertex x="0" y="0" z="0"/><vertex x="1" y="0" z="0"/><vertex x="0" y="1" z="0"/></vertices>'
            '<triangles><triangle v1="0" v2="1" v3="2"/></triangles>'
            '</mesh></object>'
            '<object id="2" type="model"><components>'
            '<component objectid="1"/><component objectid="999"/>'
            '</components></object>'
            '</resources><build><item objectid="2"/></build></model>'
        )
        missing_3mf = self.directory / "missing-ref.3mf"
        with zipfile.ZipFile(missing_3mf, "w", compression=zipfile.ZIP_DEFLATED) as zf:
            zf.writestr("3D/3dmodel.model", missing_ref_xml)
        err = self.run_cli("inspect", missing_3mf, ok=False)
        self.assertIn("missing 3mf object id", err.stderr.lower())

        empty_dag = [
            '<?xml version="1.0" encoding="UTF-8"?>',
            '<model unit="millimeter" xmlns="http://schemas.microsoft.com/3dmanufacturing/core/2015/02"><resources>',
            '<object id="1" type="model"><components/></object>',
        ]
        for lv in range(2, 26):
            empty_dag.append(
                f'<object id="{lv}" type="model"><components>'
                f'<component objectid="{lv - 1}"/><component objectid="{lv - 1}"/>'
                f'</components></object>'
            )
        empty_dag.append('</resources><build><item objectid="25"/></build></model>')
        empty_dag_3mf = self.directory / "empty-dag.3mf"
        with zipfile.ZipFile(empty_dag_3mf, "w", compression=zipfile.ZIP_DEFLATED) as zf:
            zf.writestr("3D/3dmodel.model", "".join(empty_dag))
        t_dag0 = _time.monotonic()
        err = self.run_cli("inspect", empty_dag_3mf, ok=False)
        self.assertLess(_time.monotonic() - t_dag0, 5.0, "empty 3MF DAG bomb was not memoized")
        self.assertIn("limit", err.stderr.lower())

        # 5. HTTP raw material uploads (Item 3), contact sheet exact pixel budget & RGBA zero-copy (Item 7).
        with _socket.socket(_socket.AF_INET, _socket.SOCK_STREAM) as s:
            s.bind(("127.0.0.1", 0))
            port = s.getsockname()[1]

        srv = subprocess.Popen(
            [CLI, "serve", "--host", "127.0.0.1", "--port", str(port), "--max-render-mb", "1"],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.PIPE,
        )
        base = f"http://127.0.0.1:{port}"
        try:
            for _ in range(100):
                try:
                    with _req.urlopen(f"{base}/healthz", timeout=1) as r:
                        if r.status == 200:
                            break
                except Exception:
                    _time.sleep(0.05)

            model_bytes = self.model.read_bytes()
            # Raw (non-ZIP) material upload to /render and /convert (previously broke from TempDirGuard copy-assign).
            with _req.urlopen(
                _req.Request(f"{base}/render?filename=model.glb&material=sphere&size=64&format=png",
                             data=model_bytes, method="POST"), timeout=15
            ) as r:
                self.assertEqual(r.status, 200)
                with Image.open(_io.BytesIO(r.read())) as im:
                    self.assertEqual(im.size, (64, 64))

            with _req.urlopen(
                _req.Request(f"{base}/convert?filename=model.glb&material=table",
                             data=model_bytes, method="POST"), timeout=15
            ) as r:
                self.assertEqual(r.status, 200)
                self.assertTrue(r.read().startswith(b"glTF"))

            # Contact sheet actual buffer size exceeds 1 MB even though 2*tiles = 998 KB < 1 MB:
            # 3 tiles of 204x204x4 = 499,392 + 2x2 sheet (432x468x4 = 808,704) = 1,308,096 > 1,048,576 -> HTTP 400!
            with self.assertRaises(_uerr.HTTPError) as ctx:
                _req.urlopen(
                    _req.Request(f"{base}/render?filename=model.glb&contact_sheet=1&views=front,right,back&size=204&format=png",
                                 data=model_bytes, method="POST"), timeout=15
                )
            self.assertEqual(ctx.exception.code, 400)

            # Zero-copy raw RGBA contact sheet succeeds and returns exact RGBA sheet byte count.
            # 2 views at 64x64 -> 2 cols x 1 row -> width = 2*(64+8)+8 = 152, height = 1*(64+18+8)+8 = 98
            with _req.urlopen(
                _req.Request(f"{base}/render?filename=model.glb&contact_sheet=1&views=front,right&size=64&format=rgba",
                             data=model_bytes, method="POST"), timeout=15
            ) as r:
                self.assertEqual(r.status, 200)
                self.assertEqual(len(r.read()), 152 * 98 * 4)

            # Concurrent requests that together exceed the 1 MB live budget:
            # Each request needs 256*256*4*3 = 786,432 bytes (~0.75 MB); two simultaneous requests need 1.5 MB -> 503.
            def hit_turntable(_):
                try:
                    with _req.urlopen(
                        _req.Request(f"{base}/render?filename=model.glb&motion=turntable&frames=3&size=256&format=webp",
                                     data=model_bytes, method="POST"), timeout=20
                    ) as resp:
                        return resp.status
                except _uerr.HTTPError as e:
                    return e.code

            with _cf.ThreadPoolExecutor(max_workers=4) as ex:
                statuses = list(ex.map(hit_turntable, range(4)))
            self.assertIn(200, statuses, f"expected at least one 200, got {statuses}")
            self.assertIn(503, statuses, f"expected concurrent budget exhaustion 503, got {statuses}")

            # Zipped enclosing texture folder succeeds; multiple competing texture folders rejected (Review-3 Item 5).
            tex_src = self.directory / "tex-for-zip.png"
            Image.new("RGB", (8, 8), (180, 90, 60)).save(tex_src)
            for prefix in ("", "fabric/"):
                zbuf = _io.BytesIO()
                with zipfile.ZipFile(zbuf, "w") as zf:
                    zf.write(tex_src, prefix + "fabric_basecolor.png")
                with _req.urlopen(
                    _req.Request(f"{base}/render?filename=fabric.zip&material=sphere&size=64&format=png",
                                 data=zbuf.getvalue(), method="POST"), timeout=15
                ) as r:
                    self.assertEqual(r.status, 200)
            multi_zbuf = _io.BytesIO()
            with zipfile.ZipFile(multi_zbuf, "w") as zf:
                zf.write(tex_src, "wood/wood_basecolor.png")
                zf.write(tex_src, "metal/metal_basecolor.png")
            with self.assertRaises(_uerr.HTTPError) as ctx:
                _req.urlopen(
                    _req.Request(f"{base}/render?filename=multi.zip&material=sphere&size=64&format=png",
                                 data=multi_zbuf.getvalue(), method="POST"), timeout=15
                )
            self.assertEqual(ctx.exception.code, 400)

            # Malformed HTTP numeric/selector parameters return 400 (Review-3 Item 6).
            for bad_q in (
                "size=64x64junk",
                "size=64&motion=spin&frames=2.7",
                "size=64&node=0missing",
                "size=64&clip=Slide&clip_index=1",
                "size=64&variant=0&variant_index=0",
            ):
                with self.assertRaises(_uerr.HTTPError, msg=bad_q) as ctx:
                    _req.urlopen(_req.Request(f"{base}/render?{bad_q}", data=model_bytes, method="POST"), timeout=10)
                self.assertEqual(ctx.exception.code, 400, bad_q)
        finally:
            srv.terminate()
            try:
                srv.wait(timeout=5)
            except Exception:
                srv.kill()
                srv.wait(timeout=5)
            if srv.stderr:
                srv.stderr.close()

        # 6. Warm batch environment replacement, floor texture replacement, and symlink base_dir (Review-3 Item 1).
        env_img = self.directory / "warm-env.png"
        floor_img = self.directory / "warm-floor.png"
        with subprocess.Popen(
            [CLI, "batch"], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
            cwd=self.directory, text=True,
        ) as bp:
            try:
                env_px = []
                floor_bytes = []
                for idx, color in enumerate(("red", "blue")):
                    Image.new("RGB", (256, 128), color).save(env_img)
                    Image.new("RGB", (64, 64), color).save(floor_img)
                    bp.stdin.write(json.dumps({
                        "id": f"env-{idx}", "input": str(self.model), "size": 96,
                        "output": f"warm-env-{idx}.png", "environment": str(env_img),
                        "backdrop": "environment", "force": True,
                    }) + "\n")
                    bp.stdin.write(json.dumps({
                        "id": f"flr-{idx}", "input": str(self.model), "size": 96,
                        "output": f"warm-flr-{idx}.png", "floor": "matte",
                        "floor_texture": str(floor_img), "force": True,
                    }) + "\n")
                    bp.stdin.flush()
                    r_e = json.loads(bp.stdout.readline())
                    r_f = json.loads(bp.stdout.readline())
                    self.assertTrue(r_e["ok"], r_e)
                    self.assertTrue(r_f["ok"], r_f)
                    with Image.open(self.directory / f"warm-env-{idx}.png") as im:
                        env_px.append(im.getpixel((48, 80)))
                    floor_bytes.append((self.directory / f"warm-flr-{idx}.png").read_bytes())
                self.assertGreater(env_px[0][0], env_px[0][2], env_px)
                self.assertGreater(env_px[1][2], env_px[1][0], env_px)
                self.assertNotEqual(floor_bytes[0], floor_bytes[1], "warm floor texture cache served stale bytes")
            finally:
                bp.stdin.close()
                bp.wait(timeout=15)

        if os.name != "nt":
            sym_a = self.directory / "sym-a"
            sym_b = self.directory / "sym-b"
            sym_a.mkdir()
            sym_b.mkdir()
            ext_src = fixture(sym_a, external=True)
            alias = sym_b / ext_src.name
            alias.symlink_to(ext_src)
            _shutil.copy(sym_a / "mesh data.bin", sym_b)
            Image.new("RGB", (4, 4), "blue").save(sym_b / "surface image.png")
            sym_jobs = "".join(
                json.dumps({"id": i, "op": "convert", "input": str(p), "output": f"sym-{i}.glb", "force": True}) + "\n"
                for i, p in enumerate((ext_src, alias))
            )
            res = subprocess.run([CLI, "batch"], input=sym_jobs, cwd=self.directory, text=True, capture_output=True, timeout=30)
            self.assertEqual(res.returncode, 0, res.stderr)
            self.run_cli("convert", alias, "-o", "sym-fresh.glb", "--force")
            self.assertEqual((self.directory / "sym-1.glb").read_bytes(),
                             (self.directory / "sym-fresh.glb").read_bytes())

        # 7. Morph target interior-vertex extremum & sub-100us distinct clip times (Review-3 Item 2).
        import math as _math
        morph_dir = self.directory / "morph-ext"
        morph_dir.mkdir()
        pts = []
        for i in range(1024):
            a, b = i * _math.tau / 1024, (i + 1) * _math.tau / 1024
            pts.extend([(0, 0, 0), (_math.cos(a), _math.sin(a), 0), (_math.cos(b), _math.sin(b), 0)])
        pts.extend([(0, -0.8, 0), (0.3, 0, 0), (0, 0.8, 0)])
        deltas = [(0, 0, 0)] * len(pts)
        deltas[-2] = (4.0, 0.0, 0.0)
        m_chunks = [
            b"".join(struct.pack("<3f", *p) for p in pts),
            b"".join(struct.pack("<3f", *p) for p in deltas),
            struct.pack("<ff", 0.0, 1.0),
            struct.pack("<ff", 0.0, 1.0),
        ]
        (morph_dir / "fan.bin").write_bytes(b"".join(m_chunks))
        morph_doc = {
            "asset": {"version": "2.0"}, "scene": 0, "scenes": [{"nodes": [0]}], "nodes": [{"mesh": 0}],
            "meshes": [{"weights": [0.0], "primitives": [{"attributes": {"POSITION": 0}, "targets": [{"POSITION": 1}]}]}],
            "buffers": [{"uri": "fan.bin", "byteLength": sum(len(c) for c in m_chunks)}],
            "bufferViews": [
                {"buffer": 0, "byteOffset": sum(len(c) for c in m_chunks[:i]), "byteLength": len(c)}
                for i, c in enumerate(m_chunks)
            ],
            "accessors": [
                {"bufferView": 0, "componentType": 5126, "count": len(pts), "type": "VEC3", "min": [-1, -1, 0], "max": [1, 1, 0]},
                {"bufferView": 1, "componentType": 5126, "count": len(pts), "type": "VEC3", "min": [0, 0, 0], "max": [4, 0, 0]},
                {"bufferView": 2, "componentType": 5126, "count": 2, "type": "SCALAR", "min": [0], "max": [1]},
                {"bufferView": 3, "componentType": 5126, "count": 2, "type": "SCALAR", "min": [0], "max": [1]},
            ],
            "animations": [{"name": "Blink", "samplers": [{"input": 2, "output": 3}],
                            "channels": [{"sampler": 0, "target": {"node": 0, "path": "weights"}}]}],
        }
        morph_gltf = morph_dir / "fan.gltf"
        morph_gltf.write_text(json.dumps(morph_doc))
        self.run_cli("render", morph_gltf, "--clip", "Blink", "--time", "1", "--style", "silhouette",
                     "--view", "front", "--transparent", "--size", "256", "-o", "morph-fan.png")
        with Image.open(self.directory / "morph-fan.png") as im:
            bbox = im.getchannel("A").getbbox()
            self.assertIsNotNone(bbox)
            self.assertLess(bbox[2], im.width, f"morph target tip cropped: {bbox}")

        tight_dir = self.directory / "tight-time"
        tight_dir.mkdir()
        tight_times = struct.pack("<5f", 0.0, 0.49995, 0.5, 0.51, 1.0)
        tight_trans = struct.pack("<15f", 0, 0, 0,  0, 0, 0,  3.0, 0, 0,  0, 0, 0,  0, 0, 0)
        tight_blob = pos_bytes + tight_times + tight_trans
        (tight_dir / "tight.bin").write_bytes(tight_blob)
        tight_doc = json.loads(json.dumps(spike_doc))
        tight_doc["buffers"][0] = {"uri": "tight.bin", "byteLength": len(tight_blob)}
        tight_gltf = tight_dir / "tight.gltf"
        tight_gltf.write_text(json.dumps(tight_doc))
        self.run_cli("render", tight_gltf, "--clip", "Slide", "--time", "0.5", "--style", "silhouette",
                     "--transparent", "--size", "128", "-o", "tight-t05.png")
        with Image.open(self.directory / "tight-t05.png") as im:
            self.assertIsNotNone(im.getchannel("A").getbbox(), "distinct 0.5s pose dropped by tolerance")

        # 8. JSON-escaped UTF-8 names and escaped slashes in URIs work consistently (Review-3 Item 3).
        esc_dir = self.directory / "json-esc"
        esc_dir.mkdir()
        esc_model = fixture(esc_dir, external=True)
        (esc_dir / "imgs").mkdir()
        (esc_dir / "surface image.png").rename(esc_dir / "imgs" / "pic.png")
        esc_doc = json.loads(esc_model.read_text())
        esc_doc["nodes"][0]["name"] = "Caf\u00e9"
        esc_doc["animations"][0]["name"] = "Slid\u00e9"
        esc_doc["images"][0]["uri"] = "imgs/pic.png"
        esc_text = json.dumps(esc_doc, ensure_ascii=True).replace("imgs/", "imgs\\/")
        esc_model.write_text(esc_text)
        for fast_flag in ([], ["--fast"]):
            info_esc = json.loads(self.run_cli("inspect", esc_model, "--json", *fast_flag).stdout)
            self.assertEqual(info_esc["nodes"][0]["name"], "Caf\u00e9")
            self.assertEqual(info_esc["clips"][0]["name"], "Slid\u00e9")
        self.run_cli("convert", esc_model, "-o", "esc.glb")
        self.run_cli("render", esc_model, "--node", "Caf\u00e9", "--clip", "Slid\u00e9",
                     "--size", "64", "-o", "esc.png")


if __name__ == "__main__":
    unittest.main()
