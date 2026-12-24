"use client";

import { useEffect, useRef, useState } from "react";

const passes = [
  ["part-id", "Part ID"],
  ["normals", "Normals"],
  ["depth", "Depth"],
  ["depth-color", "Color depth"],
] as const;

export function Wipe() {
  const box = useRef<HTMLDivElement>(null);
  const [x, setX] = useState(50);
  const [pass, setPass] = useState<(typeof passes)[number][0]>("part-id");
  const moved = useRef(false);

  // A short sweep when it first comes into view, to show that it moves.
  useEffect(() => {
    if (matchMedia("(prefers-reduced-motion: reduce)").matches) return;
    const el = box.current!;
    let raf = 0;
    const io = new IntersectionObserver(([e]) => {
      if (!e.isIntersecting) return;
      io.disconnect();
      const t0 = performance.now();
      const tick = (t: number) => {
        if (moved.current) return;
        const u = Math.min(1, (t - t0) / 1800);
        setX(50 + 32 * Math.sin(u * Math.PI * 2) * (1 - u));
        if (u < 1) raf = requestAnimationFrame(tick);
      };
      raf = requestAnimationFrame(tick);
    }, { threshold: 0.5 });
    io.observe(el);
    return () => { io.disconnect(); cancelAnimationFrame(raf); };
  }, []);

  const at = (clientX: number) => {
    const r = box.current!.getBoundingClientRect();
    setX(Math.max(0, Math.min(100, ((clientX - r.left) / r.width) * 100)));
  };
  const label = passes.find(([p]) => p === pass)![1];

  return (
    <figure style={{ margin: 0 }}>
      <div
        ref={box}
        className="wipe"
        style={{ "--x": `${x}%` } as React.CSSProperties}
        tabIndex={0}
        role="slider"
        aria-label={`Compare RGB with ${label}`}
        aria-valuemin={0}
        aria-valuemax={100}
        aria-valuenow={Math.round(x)}
        onPointerDown={(e) => { moved.current = true; e.currentTarget.setPointerCapture(e.pointerId); at(e.clientX); }}
        onPointerMove={(e) => e.buttons && at(e.clientX)}
        onKeyDown={(e) => {
          if (e.key === "ArrowLeft" || e.key === "ArrowRight") {
            e.preventDefault();
            moved.current = true;
            setX((v) => Math.max(0, Math.min(100, v + (e.key === "ArrowLeft" ? -5 : 5))));
          }
        }}
      >
        <img src="/renders/pack/rgb.webp" alt="" width={720} height={720} loading="lazy" />
        {passes.map(([p]) => (
          <img key={p} className="over" src={`/renders/pack/${p}.png`} alt="" width={720} height={720} loading="lazy" data-on={p === pass || undefined} />
        ))}
        <span className="line" />
      </div>
      <figcaption className="row" style={{ justifyContent: "space-between", marginTop: 14 }}>
        <span className="fig" style={{ margin: 0 }}><b>rgb.png</b> / {pass}.png</span>
        <span className="seg" role="tablist" aria-label="Pass">
          {passes.map(([p, l]) => (
            <button key={p} role="tab" aria-selected={pass === p} onClick={() => setPass(p)}>{l}</button>
          ))}
        </span>
      </figcaption>
    </figure>
  );
}
