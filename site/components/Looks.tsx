"use client";

import Link from "next/link";
import { useState } from "react";
import { catalogModels, scenes, styles } from "@/lib/catalog";
import { CopyButton } from "./CopyButton";

const sets = { Scenes: { list: scenes, dir: "scenes", flag: "--preset" }, Styles: { list: styles, dir: "styles", flag: "--style" } };
type SetName = keyof typeof sets;

export function Looks({ children }: { children: React.ReactNode }) {
  const [set, setSet] = useState<SetName>("Scenes");
  const [model, setModel] = useState(0);
  const [pick, setPick] = useState({ Scenes: "gallery", Styles: "clay-wire" });
  // Only the visible render loads at first. The rest follow once the pointer or focus reaches this section.
  const [warm, setWarm] = useState(false);
  const s = sets[set];
  const m = catalogModels[model];
  const current = pick[set];
  const desc = s.list.find(([n]) => n === current)?.[1];
  const choose = (name: string) => setPick((p) => ({ ...p, [set]: name }));
  const cmd = `frame3d render ${m.file} ${s.flag} ${current} -o out.webp`;

  return (
    <div className="looks" onPointerEnter={() => setWarm(true)} onFocus={() => setWarm(true)}>
      <div className="head">{children}</div>
      <figure style={{ margin: 0 }}>
        <div className="looks-frame">
          {s.list.filter(([name]) => warm || name === current).map(([name]) => (
            <img
              key={`${set}-${m.key}-${name}`}
              src={`/renders/${s.dir}/${m.key}/${name}.webp`}
              alt={name === current ? `${m.name} rendered with ${s.flag} ${name}` : ""}
              width={720}
              height={720}
              loading="lazy"
              style={{ opacity: name === current ? 1 : 0 }}
            />
          ))}
        </div>
        <figcaption className="fig" style={{ alignItems: "center" }}>
          <span style={{ flex: 1, minWidth: 0, overflowWrap: "anywhere" }}><b>frame3d render</b> {m.file} <span style={{ whiteSpace: "nowrap" }}>{s.flag} {current}</span></span>
          <CopyButton text={cmd} label="Copy command" />
        </figcaption>
      </figure>
      <div className="looks-side">
        <div className="row" style={{ justifyContent: "space-between" }}>
          <div className="seg" role="tablist" aria-label="Preset type">
            {(Object.keys(sets) as SetName[]).map((k) => (
              <button key={k} role="tab" aria-selected={set === k} onClick={() => setSet(k)}>{k}</button>
            ))}
          </div>
          <div className="seg" aria-label="Model">
            {catalogModels.map((c, i) => (
              <button key={c.key} aria-pressed={model === i} onClick={() => setModel(i)}>{c.name}</button>
            ))}
          </div>
        </div>
        <div className="looks-names" aria-label={set}>
          {s.list.map(([name]) => (
            <button key={name} aria-pressed={name === current} onMouseEnter={() => choose(name)} onFocus={() => choose(name)} onClick={() => choose(name)}>
              {name}
            </button>
          ))}
        </div>
        <p className="muted">{desc}</p>
        <Link className="more" href="/presets/">Browse all presets, styles, and motions</Link>
      </div>
    </div>
  );
}
