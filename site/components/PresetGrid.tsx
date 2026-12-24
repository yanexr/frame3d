"use client";

import { useEffect, useRef, useState } from "react";
import { catalogModels, swatches, environments, lighting, motions, scenes, styles, turntable, views } from "@/lib/catalog";

type Tab = { id: string; label: string; list: [string, string][]; flag: string; dir: string; perModel?: boolean; motion?: boolean; model?: string };

const zenit = catalogModels[0].file;
const bust = catalogModels[2].file;
const tabs: Tab[] = [
  { id: "scenes", label: "Scenes", list: scenes, flag: "--preset", dir: "scenes", perModel: true },
  { id: "styles", label: "Styles", list: styles, flag: "--style", dir: "styles", perModel: true },
  { id: "materials", label: "Materials", list: swatches.map((s) => [s.id, s.label]), flag: "--material", dir: "materials" },
  { id: "lighting", label: "Lighting", list: lighting, flag: "--azimuth 20 --elevation 8 --lighting", dir: "lighting", model: bust },
  { id: "views", label: "Views", list: views, flag: "--view", dir: "views", model: zenit },
  { id: "motion", label: "Motion", list: motions, flag: "--frames 24 --format webp --output-dir frames --motion", dir: "motion", motion: true, model: zenit },
  { id: "environments", label: "Environments", list: environments, flag: "--backdrop environment --environment", dir: "environments", model: zenit },
];

function Motion({ dir, name }: { dir: string; name: string }) {
  const count = name === "orbit-grid" ? 24 * turntable.elevations.length : 24;
  const [frame, setFrame] = useState(0);
  const [playing, setPlaying] = useState(false);
  const box = useRef<HTMLDivElement>(null);

  useEffect(() => {
    if (matchMedia("(prefers-reduced-motion: reduce)").matches) return;
    const io = new IntersectionObserver(([e]) => setPlaying(e.isIntersecting), { threshold: 0.6 });
    io.observe(box.current!);
    return () => io.disconnect();
  }, []);

  useEffect(() => {
    if (!playing) return;
    let stopped = false;
    const oneWay = ["crane", "push-in", "reveal"].includes(name);
    let step = 1;
    const srcs = Array.from({ length: count }, (_, i) => `/renders/${dir}/${name}/frame-${String(i).padStart(4, "0")}.webp`);
    let timer = 0;
    Promise.all(srcs.map((s) => { const im = new Image(); im.src = s; return im.decode().catch(() => {}); })).then(() => {
      if (stopped) return;
      let current = 0;
      timer = window.setInterval(() => {
        if (oneWay && (current === count - 1 || current === 0)) step = current === 0 ? 1 : -1;
        current = (current + step) % count;
        setFrame(current);
      }, 1000 / 12);
    });
    return () => { stopped = true; clearInterval(timer); };
  }, [playing, dir, name, count]);

  return (
    <div className="img" ref={box}>
      <img src={`/renders/${dir}/${name}/frame-${String(frame).padStart(4, "0")}.webp`} alt={`${name} motion, frame ${frame + 1} of ${count}`} width={400} height={400} />
      <span className="play" aria-hidden>{String(frame + 1).padStart(2, "0")}/{count}</span>
    </div>
  );
}

export function PresetGrid() {
  const [tab, setTab] = useState(tabs[0]);
  const [model, setModel] = useState(0);

  useEffect(() => {
    const t = tabs.find((x) => `#${x.id}` === location.hash);
    if (t) setTab(t);
  }, []);
  const pick = (t: Tab) => {
    setTab(t);
    history.replaceState(null, "", `#${t.id}`);
  };

  const file = tab.perModel ? catalogModels[model].file : tab.model;
  const dir = tab.perModel ? `${tab.dir}/${catalogModels[model].key}` : tab.dir;

  return (
    <>
      <div className="filters">
        <div className="seg" role="tablist" aria-label="Preset type">
          {tabs.map((t) => (
            <button key={t.id} role="tab" aria-selected={tab.id === t.id} onClick={() => pick(t)}>{t.label}</button>
          ))}
        </div>
        {tab.perModel && (
          <div className="seg" aria-label="Model">
            {catalogModels.map((c, i) => (
              <button key={c.key} aria-pressed={model === i} onClick={() => setModel(i)}>{c.name}</button>
            ))}
          </div>
        )}
      </div>
      {tab.id === "materials" && (
        <p className="muted" style={{ marginBottom: 24 }}>Sample Poly Haven materials rendered on spheres, tabletops, and simulated cloth. <a className="inline" href="/docs/materials/">Material previews guide</a></p>
      )}
      <div className={tab.id === "materials" ? "grid material-grid" : "grid"}>
        {tab.list.map(([name, desc]) => {
          const sample = tab.id === "materials" ? swatches.find((s) => s.id === name) : undefined;
          const cmd = sample
            ? ["frame3d render", sample.file,
               ...Object.entries(sample.options).map(([k, v]) => k === "camera" && typeof v === "object"
                 ? `--camera-pos ${v.position} --camera-target ${v.target} --fov ${v.fov}`
                 : "--" + k.replaceAll("_", "-") + " " + v),
               "--webp-quality 91 -o out.webp"].join(" ")
            : `frame3d render ${file} ${name === "explode" ? "--preset exploded " : ""}${tab.flag} ${name}${name === "orbit-grid" ? " --elevations " + turntable.elevations.join(",") : ""}${tab.motion ? "" : " -o out.webp"}`;
          return (
            <figure className="card" key={`${tab.id}-${dir}-${name}`}>
              {tab.motion ? (
                <Motion dir={dir} name={name} />
              ) : (
                <div className={sample ? sample.options.size === "1520x760" ? "img wide" : "img contain" : name === "silhouette" ? "img on-dark" : "img"}>
                  <img src={`/renders/${dir}/${name}.webp`} alt={`${tab.label}: ${name}`} width={sample ? Number(sample.options.size.split("x")[0]) : 720} height={sample ? 760 : 720} loading="lazy" />
                </div>
              )}
              <figcaption>
                <div className="name">
                  <b>{sample?.options.material ?? name}</b>
                  <button type="button" data-copy={cmd} aria-label={`Copy command for ${name}`}>Copy command</button>
                </div>
                <p>{desc}{sample?.options.height_map && <> · <a href="https://dl.polyhaven.org/file/ph-assets/Textures/jpg/1k/dark_rock/dark_rock_disp_1k.jpg">Height map</a></>}</p>
              </figcaption>
            </figure>
          );
        })}
      </div>
    </>
  );
}
