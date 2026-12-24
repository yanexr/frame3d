/**
 * Headless Chromium + Three.js benchmark.
 * Serves Three.js + the target GLB over localhost, renders transparent 512x512 PNGs with
 * RoomEnvironment PMREM IBL + directional key/rim lights + antialias + ACES Filmic tone mapping.
 */
import fs from "node:fs";
import http from "node:http";
import path from "node:path";
import { createRequire } from "node:module";
import { performance } from "node:perf_hooks";

const args = {};
for (let i = 2; i < process.argv.length; i += 2) {
  args[process.argv[i].replace(/^--/, "")] = process.argv[i + 1];
}

const toolsDir = args["tools-dir"];
const modelPath = path.resolve(args["model"]);
const outDir = path.resolve(args["out-dir"]);
const size = parseInt(args["size"] || "512", 10);
const frames = parseInt(args["frames"] || "1", 10);
const prefix = args["prefix"] || "threejs";
const chromeExe = args["chrome"] || "";
const useCpu = args["cpu"] === "1";

fs.mkdirSync(outDir, { recursive: true });

const require = createRequire(path.join(toolsDir, "package.json"));
let playwrightPkg;
try {
  playwrightPkg = require("playwright-core");
} catch {
  playwrightPkg = require("playwright");
}
const { chromium } = playwrightPkg;
const threeRoot = path.join(toolsDir, "node_modules", "three");

const MIME = {
  ".html": "text/html",
  ".js": "application/javascript",
  ".mjs": "application/javascript",
  ".glb": "model/gltf-binary",
};

const html = `<!doctype html>
<html><head><meta charset="utf-8"><style>
html, body { margin: 0; padding: 0; background: transparent; overflow: hidden; }
canvas { display: block; width: ${size}px; height: ${size}px; }
</style>
<script type="importmap">
{"imports":{"three":"/three/build/three.module.js","three/addons/":"/three/examples/jsm/"}}
</script></head><body>
<script type="module">
import * as THREE from "three";
import { GLTFLoader } from "three/addons/loaders/GLTFLoader.js";
import { RoomEnvironment } from "three/addons/environments/RoomEnvironment.js";

const renderer = new THREE.WebGLRenderer({ antialias: true, alpha: true, preserveDrawingBuffer: true });
renderer.setSize(${size}, ${size}, false);
renderer.setPixelRatio(1);
renderer.toneMapping = THREE.ACESFilmicToneMapping;
renderer.toneMappingExposure = 1.0;
document.body.appendChild(renderer.domElement);

const scene = new THREE.Scene();
const pmrem = new THREE.PMREMGenerator(renderer);
scene.environment = pmrem.fromScene(new RoomEnvironment(), 0.04).texture;

const key = new THREE.DirectionalLight(0xfffaf5, 2.2);
key.position.set(2, 4, 2);
scene.add(key);
const rim = new THREE.DirectionalLight(0xd6e6ff, 1.0);
rim.position.set(-3, 2, -2);
scene.add(rim);

const camera = new THREE.PerspectiveCamera(35, 1, 0.01, 1000);

const loader = new GLTFLoader();
const t0 = performance.now();
const gltf = await loader.loadAsync("/model.glb");
scene.add(gltf.scene);

const box = new THREE.Box3().setFromObject(gltf.scene);
const center = box.getCenter(new THREE.Vector3());
const sphere = box.getBoundingSphere(new THREE.Sphere());
const radius = Math.max(sphere.radius, 1e-4);
camera.near = Math.max(radius * 0.01, 0.001);
camera.far = radius * 100;
camera.updateProjectionMatrix();
const dist = (radius * 1.02) / Math.sin(THREE.MathUtils.degToRad(35 * 0.5));
const elev = THREE.MathUtils.degToRad(18);
const loadMs = performance.now() - t0;

window.__renderAnglePng = (azDeg) => {
  const az = THREE.MathUtils.degToRad(azDeg);
  camera.position.set(
    center.x + dist * Math.cos(elev) * Math.sin(az),
    center.y + dist * Math.sin(elev),
    center.z + dist * Math.cos(elev) * Math.cos(az)
  );
  camera.lookAt(center);
  renderer.render(scene, camera);
  return renderer.domElement.toDataURL("image/png");
};
window.__loadMs = loadMs;
window.__ready = true;
</script></body></html>`;

const server = http.createServer((req, res) => {
  const url = req.url.split("?")[0];
  if (url === "/") {
    res.writeHead(200, { "Content-Type": "text/html" });
    res.end(html);
    return;
  }
  if (url === "/model.glb") {
    res.writeHead(200, { "Content-Type": "model/gltf-binary" });
    fs.createReadStream(modelPath).pipe(res);
    return;
  }
  if (url.startsWith("/three/")) {
    const filePath = path.join(threeRoot, url.slice("/three/".length));
    if (fs.existsSync(filePath) && fs.statSync(filePath).isFile()) {
      res.writeHead(200, { "Content-Type": MIME[path.extname(filePath)] || "application/octet-stream" });
      fs.createReadStream(filePath).pipe(res);
      return;
    }
  }
  res.writeHead(404);
  res.end();
});

await new Promise((resolve) => server.listen(0, "127.0.0.1", resolve));
const port = server.address().port;

const tStart = performance.now();
const launchOpts = {
  headless: true,
  args: useCpu
    ? ["--use-gl=angle", "--use-angle=swiftshader", "--enable-unsafe-swiftshader"]
    : ["--use-gl=angle", "--enable-webgl", "--ignore-gpu-blocklist"],
};
if (chromeExe) launchOpts.executablePath = chromeExe;

const browser = await chromium.launch(launchOpts);
const page = await browser.newPage({ viewport: { width: size, height: size } });
await page.goto(`http://127.0.0.1:${port}/`, { waitUntil: "domcontentloaded" });
await page.waitForFunction(() => window.__ready === true, { timeout: 60000 });
const loadMs = await page.evaluate(() => window.__loadMs);

const frameTimesMs = [];
for (let f = 0; f < frames; f++) {
  const az = 35 + (360 * f) / Math.max(frames, 1);
  const tf0 = performance.now();
  const dataUrl = await page.evaluate((a) => window.__renderAnglePng(a), az);
  const outFile = path.join(outDir, `${prefix}_${String(f).padStart(3, "0")}.png`);
  fs.writeFileSync(outFile, Buffer.from(dataUrl.slice("data:image/png;base64,".length), "base64"));
  frameTimesMs.push(performance.now() - tf0);
}

await browser.close();
server.close();
const totalMs = performance.now() - tStart;

console.log(
  "BENCH_JSON:" +
    JSON.stringify({
      import_ms: Number(loadMs.toFixed(2)),
      frame_times_ms: frameTimesMs.map((x) => Number(x.toFixed(2))),
      total_ms: Number(totalMs.toFixed(2)),
    })
);
