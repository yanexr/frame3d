// Renders every image on the site with Frame3D itself, in one warm `frame3d batch` session.
//
//   node scripts/render.mjs            render missing images
//   node scripts/render.mjs --force    render everything again
//   node scripts/render.mjs hero       only jobs whose id starts with "hero"
//
// Models are read from MODELS (default: ../../example-3d-models).
// Uses FRAME3D_BIN if set, otherwise Docker with FRAME3D_IMAGE (default ghcr.io/yanexr/frame3d:cpu).

import { scenes, styles, views, lighting, motions, environments, turntable, swatches } from "../lib/catalog.ts";
import { spawn } from "node:child_process";
import { existsSync, mkdirSync, renameSync, statSync, writeFileSync } from "node:fs";
import { dirname, join, resolve } from "node:path";
import { fileURLToPath } from "node:url";

const root = resolve(dirname(fileURLToPath(import.meta.url)), "..");
const modelsDir = resolve(process.env.MODELS ?? join(root, "../../example-3d-models"));
const outDir = join(root, "public/renders");
const force = process.argv.includes("--force");
const filter = process.argv.slice(2).find((a) => !a.startsWith("--"));

export const models = {
  zenit: { file: "zenit_6_camera.glb", name: "Zenit 6 camera" },
  lounge: { file: "mid_century_lounge_chair_4k.gltf/mid_century_lounge_chair_4k.gltf", name: "Lounge chair" },
  armchair: { file: "modern_arm_chair_01_4k.gltf/modern_arm_chair_01_4k.gltf", name: "Arm chair" },
  shuttle: { file: "orbiter_space_shuttle_ov-103_discovery.glb", name: "Space Shuttle Discovery" },
  trike: { file: "animated_triceratops_skeleton.glb", name: "Triceratops skeleton" },
  bust: { file: "sculpture_bust_of_roza_loewenfeld.glb", name: "Bust of Roza Loewenfeld" },
  violin: { file: "violin.glb", name: "Violin" },
  sakura: { file: "cc0___sakura_cherry_blossom.glb", name: "Sakura tree" },
  base: { file: "base_basic_shaded.glb", name: "Knight" },
  drill: { file: "Drill_01_4k.gltf/Drill_01_4k.gltf", name: "Drill" },
  watch: { file: "digital_wrist_watch_4k.gltf/digital_wrist_watch_4k.gltf", name: "Wrist watch" },
  apple: { file: "food_apple_01_4k.gltf/food_apple_01_4k.gltf", name: "Apple" },
  microscope: { file: "industrial_microscope_4k.gltf/industrial_microscope_4k.gltf", name: "Microscope" },
  spray: { file: "lubricant_spray_4k.gltf/lubricant_spray_4k.gltf", name: "Spray can" },
  jerrycan: { file: "plastic_jerrycan_4k.gltf/plastic_jerrycan_4k.gltf", name: "Jerrycan" },
  spectacles: { file: "round_spectacles_4k.gltf/round_spectacles_4k.gltf", name: "Spectacles" },
};

const jobs = [];
const job = (id, model, out, opts) => jobs.push({ id, model, out, opts });

// One request per resolution keeps the camera pivot and fit identical across rings.
// Preserve the public angle URLs while mapping the native ring-major frame indices.
const angleFiles = turntable.elevations.flatMap((el) =>
  Array.from({ length: turntable.azimuths }, (_, i) => `e${el}-a${Math.round(i * 360 / turntable.azimuths)}.webp`));
for (const size of [960, 480]) {
  job(`hero-${size}`, "zenit", `zenit/${size}`, {
    motion: "orbit-grid", frames: turntable.azimuths, elevations: turntable.elevations,
    projection: "perspective", fov: 28, size, format: "webp", webp_quality: 84,
  });
}

// Preset catalog: scenes and styles on three models.
for (const m of ["zenit", "lounge", "bust"]) {
  for (const [s] of scenes) job(`scene-${m}-${s}`, m, `scenes/${m}/${s}.webp`, { preset: s, size: 720 });
  for (const [s] of styles) job(`style-${m}-${s}`, m, `styles/${m}/${s}.webp`, { style: s, size: 720 });
}
for (const [v] of views) job(`view-${v}`, "zenit", `views/${v}.webp`, { view: v, size: 480 });
for (const [l] of lighting) job(`light-${l}`, "bust", `lighting/${l}.webp`, { lighting: l, size: 480, azimuth: 20, elevation: 8 });
for (const [e] of environments) job(`env-${e}`, "zenit", `environments/${e}.webp`, { environment: e, backdrop: "environment", size: 480 });
for (const [m] of motions) {
  job(`motion-${m}`, "zenit", `motion/${m}`, { ...(m === "explode" ? { preset: "exploded" } : {}), ...(m === "orbit-grid" ? { elevations: turntable.elevations } : {}), motion: m, frames: 24, format: "webp", size: 400 });
}

for (const { id, file, options } of swatches) {
  job("swatch-" + id, file, "materials/" + id + ".webp", { ...options, webp_quality: 91 });
}

// Desktop: thumbnails like the Explorer extension draws them (transparent, soft shadow),
// with framing adjusted per model so flat or off-axis assets read cleanly at icon size.
const thumbOverrides = {
  apple: { elevation: 22, zoom: 0.92 },
  bust: { azimuth: -28, elevation: 14 },
  drill: { azimuth: -38, elevation: 16 },
  sakura: { nodes: ["QS1222-W01-1all-3_5"] },
  shuttle: { azimuth: 38, elevation: 24 },
  spectacles: { azimuth: 28, elevation: 24 },
  violin: { azimuth: 35, elevation: 52 },
  watch: { azimuth: 35, elevation: 55 },
};
for (const m of Object.keys(models)) {
  job(`thumb-${m}`, m, `thumbs/${m}.webp`, {
    lighting: "showroom", transparent: true, floor: "shadow-catcher",
    azimuth: 32, elevation: 16, size: 256, ...(thumbOverrides[m] ?? {}),
  });
}

// Pipelines: data pack passes, sheets, animation, product cutouts.
job("pack", "zenit", "pack", { data_pack: true, preset: "product", size: 720 });
job("pack-color", "zenit", "pack/depth-color.png", { preset: "product", style: "depth-color", size: 720 });
job("sheet-inspect", "trike", "sheets/inspect.webp", { inspect_sheet: true, azimuth: 62, size: 400, preset: "studio-sweep" });
job("sheet-ortho", "shuttle", "sheets/ortho.webp", { ortho_sheet: true, size: 280, preset: "cad" });
job("sheet-contact", "armchair", "sheets/contact.webp", { contact_sheet: true, size: 360, preset: "studio-sweep" });
const productOverrides = {
  watch: { azimuth: 35, elevation: 58 },
  violin: { azimuth: 35, elevation: 52 },
  drill: { azimuth: -38, elevation: 16 },
  spectacles: { azimuth: 28, elevation: 24 },
  apple: { elevation: 22, zoom: 0.92 },
};
for (const m of ["watch", "spray", "jerrycan", "spectacles", "drill", "apple", "microscope", "violin"]) {
  job(`product-${m}`, m, `products/${m}.webp`, { preset: "product", transparent: true, size: 400, ...(productOverrides[m] ?? {}) });
}

// ---------------------------------------------------------------------------

const bin = process.env.FRAME3D_BIN;
const samples = join(root, "samples");
const image = process.env.FRAME3D_IMAGE ?? "ghcr.io/yanexr/frame3d:cpu";
const inModel = (m) => {
  // Poly Haven material downloads unpack to e.g. oak_wood_planks_4k.gltf/<same filename>.
  const file = models[m]?.file ?? (m + "/" + m);
  return bin ? join(modelsDir, file) : "/m/" + file;
};
const inOut = (p) => (bin ? join(outDir, p) : `/o/${p}`);

const missing = (j) => {
  const path = join(outDir, j.out);
  if (j.id.startsWith("hero-")) return angleFiles.some((file) => !existsSync(join(path, file)));
  if (j.opts.data_pack) return !existsSync(join(path, "camera.json"));
  if (j.opts.motion) {
    const count = j.opts.frames * (j.opts.motion === "orbit-grid" ? turntable.elevations.length : 1);
    return Array.from({ length: count }, (_, i) => `frame-${String(i).padStart(4, "0")}.webp`).some((file) => !existsSync(join(path, file)));
  }
  return !existsSync(path);
};
const matches = (id) => !filter || (filter === "catalog"
  ? !id.startsWith("hero-")
  : filter === "studios"
    ? /^(swatch-|scene-.*-(outdoor|gallery|surface)$|light-(outdoor|swatch|raking)$|env-swatch$)/.test(id)
  : filter === "diagnostics"
    ? id.startsWith("pack") || /-(depth|depth-color|silhouette|blueprint)$/.test(id)
    : id.startsWith(filter));
const todo = jobs.filter((j) => matches(j.id) && (force || missing(j)));
const inspects = Object.keys(models).map((m) => ({ id: `inspect-${m}`, op: "inspect", input: inModel(m) }));
const lines = [
  ...inspects,
  ...todo.map((j) => {
    const dir = j.opts.motion || j.opts.clip || j.opts.data_pack;
    if (dir) mkdirSync(join(outDir, j.out), { recursive: true });
    else mkdirSync(dirname(join(outDir, j.out)), { recursive: true });
    if (j.opts.height_map) {
      j.opts.height_map = bin ? join(samples, j.opts.height_map) : "/samples/" + j.opts.height_map;
    }
    return { id: j.id, input: inModel(j.model), [dir ? "output_dir" : "output"]: inOut(j.out), force: true, ...j.opts };
  }),
];

console.log(`${todo.length} renders, ${inspects.length} inspections`);
const args = bin
  ? ["batch"]
  : ["run", "--rm", "-i", "-v", `${modelsDir}:/m:ro`, "-v", `${samples}:/samples:ro`, "-v", `${outDir}:/o`, image, "batch"];
const child = spawn(bin ?? "docker", args, { stdio: ["pipe", "pipe", "inherit"], env: { ...process.env, MSYS_NO_PATHCONV: "1" } });
child.stdin.end(lines.map((l) => JSON.stringify(l)).join("\n") + "\n");

const stats = {};
let buffer = "";
let done = 0;
let failed = false;
child.stdout.on("data", (chunk) => {
  buffer += chunk;
  let nl;
  while ((nl = buffer.indexOf("\n")) >= 0) {
    const res = JSON.parse(buffer.slice(0, nl));
    buffer = buffer.slice(nl + 1);
    if (!res.ok) {
      failed = true;
      console.error(`  ${res.id}: ${res.error}`);
    } else if (String(res.id).startsWith("hero-")) {
      const dir = join(outDir, todo.find((j) => j.id === res.id).out);
      if (res.shots !== angleFiles.length) throw new Error("Unexpected orbit-grid frame count");
      angleFiles.forEach((file, i) => renameSync(join(dir, `frame-${String(i).padStart(4, "0")}.webp`), join(dir, file)));
    }
    if (String(res.id).startsWith("inspect-") && res.ok) {
      const key = res.id.slice(8);
      const s = res.info.stats;
      stats[key] = {
        name: models[key].name,
        file: models[key].file.split("/").pop(),
        bytes: statSync(join(modelsDir, models[key].file)).size,
        triangles: s.triangle_count,
        vertices: s.vertex_count,
        textures: s.texture_count,
        animations: res.info.clips.length,
        size: res.info.bounds?.size ?? null,
      };
    } else if (++done % 25 === 0) {
      console.log(`  ${done}/${todo.length}`);
    }
  }
});
child.on("close", (code) => {
  if (Object.keys(stats).length) writeFileSync(join(root, "lib/models.json"), JSON.stringify(stats, null, 2) + "\n");
  process.exitCode = failed ? 1 : code ?? 1;
  console.log(process.exitCode === 0 ? "done" : "render failed");
});
