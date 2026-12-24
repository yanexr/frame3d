"use client";

import { useState } from "react";
import { facets, logoPath } from "./Logo";

type P = [number, number];

// Distance from a point to a triangle; 0 inside it.
function dist(p: P, t: P[]) {
  const side = (a: P, b: P) => (b[0] - a[0]) * (p[1] - a[1]) - (b[1] - a[1]) * (p[0] - a[0]);
  const s = [side(t[0], t[1]), side(t[1], t[2]), side(t[2], t[0])];
  if (s.every((v) => v >= 0) || s.every((v) => v <= 0)) return 0;
  let best = Infinity;
  for (let i = 0; i < 3; i++) {
    const a = t[i], b = t[(i + 1) % 3];
    const dx = b[0] - a[0], dy = b[1] - a[1];
    const k = Math.max(0, Math.min(1, ((p[0] - a[0]) * dx + (p[1] - a[1]) * dy) / (dx * dx + dy * dy)));
    best = Math.min(best, Math.hypot(p[0] - a[0] - k * dx, p[1] - a[1] - k * dy));
  }
  return best;
}

/** The mark with each facet filling in orange under the pointer. The nearest facet wins, so the edges count too. */
export function LiveMark() {
  const [on, setOn] = useState(-1);
  return (
    <svg
      className="live-mark"
      viewBox="0 0 512 512"
      aria-hidden
      onPointerMove={(e) => {
        const r = e.currentTarget.getBoundingClientRect();
        const p: P = [((e.clientX - r.left) / r.width) * 512, ((e.clientY - r.top) / r.height) * 512];
        let best = -1, d = Infinity;
        facets.forEach((t, i) => { const v = dist(p, t); if (v < d) { d = v; best = i; } });
        setOn(best);
      }}
      onPointerLeave={() => setOn(-1)}
    >
      {facets.map((t, i) => (
        <polygon key={i} points={t.join(" ")} data-on={i === on || undefined} />
      ))}
      <path d={logoPath} fill="currentColor" fillRule="evenodd" />
    </svg>
  );
}
