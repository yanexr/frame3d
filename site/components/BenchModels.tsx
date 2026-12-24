"use client";

import { useState } from "react";
import { Bars, type BarRow } from "./Bars";

type Props = {
  models: readonly string[];
  info: Record<string, string>;
  gpu: Record<string, BarRow[]>;
  cpu: Record<string, BarRow[]>;
};

const renders = [
  ["frame3d", "Frame3D"],
  ["threejs", "Three.js + Chrome"],
  ["f3d", "F3D 4.0"],
  ["blender", "Blender 5.3 EEVEE"],
] as const;

export function BenchModels({ models, info, gpu, cpu }: Props) {
  const [m, setM] = useState(models[0]);
  return (
    <div style={{ display: "grid", gridTemplateColumns: "minmax(0, 1fr)", gap: 40 }}>
      <div className="row" style={{ justifyContent: "space-between" }}>
        <div className="seg" role="tablist" aria-label="Model">
          {models.map((x) => (
            <button key={x} role="tab" aria-selected={m === x} onClick={() => setM(x)}>{x}</button>
          ))}
        </div>
        <span className="fig" style={{ margin: 0 }}>{m}.glb · {info[m]}</span>
      </div>
      <div className="bench-page">
        <div>
          <h3>GPU (warm)</h3>
          <p className="sub">Radeon RX 580, 24 frames in a single session</p>
          <Bars rows={gpu[m]} />
        </div>
        <div>
          <h3>CPU only (Docker)</h3>
          <p className="sub">4 CPU cores, no GPU, 12 frames</p>
          <Bars rows={cpu[m]} />
        </div>
      </div>
      <div>
        <h3 style={{ marginBottom: 4 }}>Rendered output</h3>
        <p className="sub">512 × 512 GPU output from each tool. Default framing and lighting differ slightly between renderers.</p>
        <div className="compare">
          {renders.map(([k, label]) => (
            <figure key={k}>
              <img src={`/renders/compare/${k}_${m}.webp`} alt={`${m} rendered by ${label}`} width={512} height={512} loading="lazy" />
              <figcaption>{label}</figcaption>
            </figure>
          ))}
        </div>
      </div>
    </div>
  );
}
