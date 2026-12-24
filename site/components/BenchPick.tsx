"use client";

import Link from "next/link";
import { useState } from "react";
import { Bars, type BarRow } from "./Bars";
import { cpuWarm, gpuCold, gpuWarm, imageSizes } from "@/lib/bench";

const short = (rows: BarRow[], unit: string) =>
  rows.map((r) => ({ ...r, label: r.label.replace(/ \(.*\)$/, ""), text: `${r.value.toLocaleString("en-US")} ${unit}` }));

const metrics = [
  { id: "gpu", label: "GPU frame", unit: "ms", rows: short(gpuWarm.DamagedHelmet, "ms"), what: "Warm frame time on GPU (DamagedHelmet.glb, 512 × 512 PNG)" },
  { id: "cpu", label: "CPU frame", unit: "ms", rows: short(cpuWarm.DamagedHelmet, "ms"), what: "Warm frame time on 4 CPU cores in Docker, with no GPU" },
  { id: "cold", label: "Cold start", unit: "ms", rows: short(gpuCold, "ms"), what: "Single CLI invocation from launch to written PNG" },
  { id: "size", label: "Docker size", unit: "MB", rows: short(imageSizes, "MB").map((r) => ({ ...r, label: r.label.replace("Frame3D cpu-swiftshader", "Frame3D (SwiftShader)").replace("Frame3D cpu", "Frame3D (llvmpipe)") })), what: "Compressed Docker image size for CPU rendering" },
];

export function BenchPick() {
  const [i, setI] = useState(0);
  const m = metrics[i];
  const us = m.rows.find((r) => r.us)!;
  return (
    <div className="bench">
      <div style={{ display: "grid", gap: 20 }}>
        <div className="bench-big" aria-live="polite">
          {us.value.toLocaleString("en-US")}<small>{m.unit}</small>
        </div>
        <p className="muted" style={{ maxWidth: 360 }}>{m.what}</p>
      </div>
      <div className="bench-side">
        <div className="seg" role="tablist" aria-label="Benchmark">
          {metrics.map((x, j) => (
            <button key={x.id} role="tab" aria-selected={i === j} onClick={() => setI(j)}>{x.label}</button>
          ))}
        </div>
        <Bars rows={m.rows} />
        <Link className="more" href="/benchmarks/">Full benchmark methodology</Link>
      </div>
    </div>
  );
}
