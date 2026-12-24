// Benchmark numbers from the repository README (bench/compare/). Lower is better everywhere.
import type { BarRow } from "@/components/Bars";

export const tools = ["Frame3D", "Three.js + Chrome", "F3D 4.0", "Blender 5.3 EEVEE"] as const;
export const benchModels = ["DamagedHelmet", "ToyCar", "AntiqueCamera", "torus-524k"] as const;
export type BenchModel = (typeof benchModels)[number];

export const modelInfo: Record<BenchModel, string> = {
  DamagedHelmet: "3.8 MB",
  ToyCar: "5.4 MB",
  AntiqueCamera: "17.5 MB",
  "torus-524k": "524K triangles",
};

const ms = (v: number) => `${v.toLocaleString("en-US")} ms`;
const fps = (v: number) => `${Math.round(1000 / v)} FPS`;
const rows = (values: number[], names: readonly string[], fmt: (v: number) => string) =>
  values.map((value, i) => ({ label: names[i], value, text: fmt(value), us: i === 0 }));

// Warm GPU frame time, 512 x 512 PNG, in the order of `tools`.
const warm: Record<BenchModel, number[]> = {
  DamagedHelmet: [7.5, 8.3, 51.7, 143.6],
  ToyCar: [8.7, 9.5, 36.2, 208.2],
  AntiqueCamera: [8.1, 7.4, 29.6, 131.2],
  "torus-524k": [12.0, 7.4, 34.6, 174.3],
};

export const gpuWarm = Object.fromEntries(
  benchModels.map((m) => [m, rows(warm[m], tools, (v) => `${ms(v)}, ${fps(v)}`)]),
) as Record<BenchModel, BarRow[]>;

// Cold CLI run, DamagedHelmet: start, load, render, write, exit.
export const gpuCold = rows([263, 1817, 771, 3350], tools, ms);

// CPU-only Docker containers at --cpus=4, warm throughput.
const cpuTools = ["Frame3D (llvmpipe)", "Three.js + Chromium (SwiftShader)", "F3D 4.0 (llvmpipe)"];
const cpu: Record<BenchModel, number[]> = {
  DamagedHelmet: [73.6, 122.8, 333.7],
  ToyCar: [183.9, 908.2, 258.5],
  AntiqueCamera: [58.3, 121.2, 168.2],
  "torus-524k": [227.3, 528.0, 356.4],
};
export const cpuWarm = Object.fromEntries(
  benchModels.map((m) => [m, rows(cpu[m], cpuTools, (v) => `${ms(v)}, ${(1000 / v).toFixed(1)} FPS`)]),
) as Record<BenchModel, BarRow[]>;

// Docker images for CPU rendering, compressed / uncompressed MB.
const images: [string, number, number][] = [
  ["Frame3D cpu-swiftshader", 9.3, 30.8],
  ["Frame3D cpu", 64.9, 264],
  ["F3D 4.0", 189.4, 820],
  ["Three.js + Chromium", 493.5, 2110],
];
const mb = (v: number) => (v >= 1000 ? `${(v / 1000).toFixed(2)} GB` : `${v} MB`);
export const imageSizes: BarRow[] = images.map(([label, c]) => ({ label, value: c, text: mb(c), us: label.startsWith("Frame3D") }));
export const imageSizesFull: BarRow[] = images.map(([label, c, u]) => ({ label, value: u, text: `${mb(u)}, ${mb(c)} compressed`, us: label.startsWith("Frame3D") }));
