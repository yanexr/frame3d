"use client";

import { useCallback, useEffect, useRef, useState } from "react";

type Props = {
  base: string;          // e.g. /renders/zenit
  label: string;         // model name for the HUD
  azimuths: number;      // frames per ring
  elevations: number[];  // degrees, one ring each
  start: [number, number]; // [azimuth index, elevation index]
};


export function Turntable({ base, label, azimuths, elevations, start }: Props) {
  const canvas = useRef<HTMLCanvasElement>(null);
  const frames = useRef<Map<string, HTMLImageElement>>(new Map());
  const pos = useRef({ az: start[0], el: start[1] });
  const [view, setView] = useState({ az: start[0], el: start[1] });
  const [loaded, setLoaded] = useState(0);
  const [dragging, setDragging] = useState(false);
  const touched = useRef(false);
  const size = useRef(960);
  const step = 360 / azimuths;
  const [painted, setPainted] = useState(false);

  const key = (az: number, el: number) => `${el}-${az}`;

  const draw = useCallback(() => {
    const c = canvas.current;
    const { az, el } = pos.current;
    // Show the nearest loaded frame on this ring while the exact one is still loading.
    let img: HTMLImageElement | undefined;
    for (let d = 0; d < azimuths && !img; d++) {
      img = frames.current.get(key((az + d) % azimuths, el)) ?? frames.current.get(key((az - d + azimuths) % azimuths, el));
    }
    if (!c || !img) return;
    const ctx = c.getContext("2d");
    if (!ctx) return;
    ctx.clearRect(0, 0, c.width, c.height);
    ctx.drawImage(img, 0, 0, c.width, c.height);
    setPainted(true);
  }, [azimuths]);

  const go = useCallback((az: number, el: number) => {
    const a = ((Math.round(az) % azimuths) + azimuths) % azimuths;
    const e = Math.max(0, Math.min(elevations.length - 1, el));
    pos.current = { az: a, el: e };
    setView({ az: a, el: e });
    draw();
  }, [azimuths, elevations.length, draw]);

  // Decode the current ring on demand. Keep a second ring for a quick tilt back.
  // Choose the closest missing angle again after each decode so dragging takes priority.
  const previousRing = useRef(start[1]);
  useEffect(() => {
    const c = canvas.current!;
    const w = c.getBoundingClientRect().width * (window.devicePixelRatio || 1);
    if (!frames.current.size) {
      size.current = w > 560 ? 960 : 480;
      c.width = c.height = size.current;
    }
    const el = view.el;
    const cache = frames.current;
    for (const id of cache.keys()) {
      if (!id.startsWith(`${el}-`) && !id.startsWith(`${previousRing.current}-`)) cache.delete(id);
    }
    previousRing.current = el;
    const pending = new Set(Array.from({ length: azimuths }, (_, i) => i).filter((az) => !cache.has(key(az, el))));
    let count = azimuths - pending.size;
    let cancelled = false;
    setLoaded(count);
    draw();
    const worker = async () => {
      while (!cancelled && pending.size) {
        const a = pos.current.az;
        let az = a;
        for (let d = 0; d <= azimuths / 2; ++d) {
          az = (a + d) % azimuths;
          if (pending.has(az)) break;
          az = (a + azimuths - d) % azimuths;
          if (pending.has(az)) break;
        }
        pending.delete(az);
        const img = new Image();
        img.src = `${base}/${size.current}/e${elevations[el]}-a${Math.round(az * 360 / azimuths)}.webp`;
        try { await img.decode(); } catch { continue; }
        if (cancelled) return;
        cache.set(key(az, el), img);
        setLoaded(++count);
        if (az === pos.current.az || !cache.has(key(pos.current.az, el))) draw();
      }
    };
    for (let i = 0; i < 5; i++) void worker();
    return () => { cancelled = true; };
  }, [azimuths, base, draw, elevations, view.el]);

  // A single slow turn once the first ring is in, unless the visitor got there first.
  const ringReady = loaded >= azimuths;
  useEffect(() => {
    if (!ringReady || touched.current || matchMedia("(prefers-reduced-motion: reduce)").matches) return;
    const from = start[0] - azimuths;
    const t0 = performance.now();
    let raf = 0;
    const tick = (t: number) => {
      if (touched.current) return;
      const u = Math.min(1, (t - t0) / 3200);
      const ease = u * u * (3 - 2 * u);
      go(from + (start[0] - from) * ease, pos.current.el);
      if (u < 1) raf = requestAnimationFrame(tick);
    };
    raf = requestAnimationFrame(tick);
    return () => cancelAnimationFrame(raf);
  }, [ringReady, azimuths, start, go]);

  // Drag with a little inertia.
  const drag = useRef<{ x: number; y: number; az: number; el: number; vx: number; lx: number; lt: number; px: number } | null>(null);
  const spin = useRef(0);
  useEffect(() => () => cancelAnimationFrame(spin.current), []);
  const onDown = (e: React.PointerEvent) => {
    touched.current = true;
    cancelAnimationFrame(spin.current);
    (e.currentTarget as HTMLElement).setPointerCapture(e.pointerId);
    // Dragging across the whole stage turns the model a little less than once.
    const px = (e.currentTarget as HTMLElement).getBoundingClientRect().width / (azimuths * 0.8);
    drag.current = { x: e.clientX, y: e.clientY, az: pos.current.az, el: pos.current.el, vx: 0, lx: e.clientX, lt: performance.now(), px };
    setDragging(true);
  };
  const onMove = (e: React.PointerEvent) => {
    const d = drag.current;
    if (!d) return;
    const now = performance.now();
    d.vx = (e.clientX - d.lx) / Math.max(1, now - d.lt);
    d.lx = e.clientX;
    d.lt = now;
    const el = e.pointerType === "touch" ? d.el : d.el + Math.round((e.clientY - d.y) / 60);
    go(d.az - (e.clientX - d.x) / d.px, el);
  };
  const onUp = () => {
    const d = drag.current;
    drag.current = null;
    setDragging(false);
    if (!d || Math.abs(d.vx) < 0.15 || matchMedia("(prefers-reduced-motion: reduce)").matches) return;
    let v = (-d.vx * 16) / d.px;
    let acc = pos.current.az;
    const tick = () => {
      v *= 0.92;
      acc += v;
      go(acc, pos.current.el);
      if (Math.abs(v) > 0.05) spin.current = requestAnimationFrame(tick);
    };
    spin.current = requestAnimationFrame(tick);
  };
  const onKey = (e: React.KeyboardEvent) => {
    const moves: Record<string, [number, number]> = { ArrowLeft: [1, 0], ArrowRight: [-1, 0], ArrowUp: [0, 1], ArrowDown: [0, -1] };
    const m = moves[e.key];
    if (!m) return;
    e.preventDefault();
    touched.current = true;
    cancelAnimationFrame(spin.current);
    go(pos.current.az + m[0], pos.current.el + m[1]);
  };

  const az = Math.round(view.az * step * 100) / 100;
  const el = elevations[view.el];
  const pad = (n: number) => String(Math.round(n)).padStart(3, "0");
  const tilt = (idx: number) => { touched.current = true; cancelAnimationFrame(spin.current); go(pos.current.az, idx); };

  return (
    <figure className="tt" style={{ margin: 0 }}>
      <div
        className={`tt-stage${dragging ? " dragging" : ""}`}
        tabIndex={0}
        role="img"
        aria-label={`${label}, azimuth ${az} degrees, elevation ${el} degrees. Drag or use the arrow keys to rotate.`}
        onPointerDown={onDown}
        onPointerMove={onMove}
        onPointerUp={onUp}
        onPointerCancel={onUp}
        onKeyDown={onKey}
      >
        <div className="corners" />
        {/* First frame for the initial paint; the canvas takes over once frames are decoded. */}
        {!painted && <img src={`${base}/480/e${elevations[start[1]]}-a${Math.round(start[0] * 360 / azimuths)}.webp`} alt="" fetchPriority="high" />}
        <canvas ref={canvas} />
      </div>
      <figcaption className="tt-hud">
        <span className={`rec${loaded < azimuths ? " loading" : ""}`}>az {pad(az)}° el {pad(el)}°</span>
        <span className="tt-el" aria-label="Camera elevation">
          {elevations.map((v, idx) => (
            <button key={v} type="button" aria-pressed={idx === view.el} aria-label={`Elevation ${v} degrees`} onClick={() => tilt(idx)}>{v}°</button>
          ))}
        </span>
      </figcaption>
    </figure>
  );
}
