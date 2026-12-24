"use client";

import Link from "next/link";
import { useState } from "react";

const sets = [
  { key: "oak_wood_planks", label: "Oak planks", shapes: ["sphere", "table"] },
  { key: "dark_rock", label: "Dark rock", shapes: ["sphere", "table"] },
  { key: "velour_velvet", label: "Velvet", shapes: ["drape", "folds"] },
  { key: "fabric_pattern_07", label: "Gingham", shapes: ["drape", "folds"] },
] as const;

export function Materials() {
  const [i, setI] = useState(0);
  const m = sets[i];
  return (
    <div>
      <div className="mat">
        {[0, 1].map((slot) => (
          <div key={slot} className={slot ? "mat-b" : "mat-a"}>
            {sets.map((s, j) => (
              <img
                key={s.key}
                src={`/renders/materials/${s.key}-${s.shapes[slot]}.webp`}
                alt={j === i ? `${s.label} on a ${s.shapes[slot]}` : ""}
                width={slot ? 1520 : 760}
                height={760}
                loading="lazy"
                data-off={j !== i || undefined}
              />
            ))}
          </div>
        ))}
      </div>
      <div className="row" style={{ justifyContent: "space-between", marginTop: 20, gap: 20 }}>
        <div className="mat-pick" style={{ marginTop: 0 }} aria-label="Material">
          {sets.map((s, j) => (
            <button key={s.key} aria-pressed={j === i} onClick={() => setI(j)}>
              <img src={`/renders/materials/${s.key}-${s.shapes[1]}.webp`} alt="" width={28} height={28} loading="lazy" />
              {s.label}
            </button>
          ))}
        </div>
        <p className="fig" style={{ margin: 0 }}><b>--material</b> {m.shapes.join(" / ")}</p>
      </div>
      <p style={{ marginTop: 28 }}><Link className="more" href="/docs/materials/">Material previews</Link></p>
    </div>
  );
}
