"use client";

import { useLayoutEffect, useMemo, useRef, useState } from "react";
import models from "@/lib/models.json";

// A Windows 11 File Explorer window in dark mode, showing what the Frame3D shell extension adds:
// transparent thumbnails in the icon view, the model summary in the tooltip, and five columns you can sort by.

type Row = { key: string; file: string; triangles: number; vertices: number; textures: number; animations: number; size: number[] | null; bytes: number; date: string };
type ColId = "name" | "triangles" | "vertices" | "dims" | "textures" | "animations" | "bytes";
type Col = { id: ColId; label: string; num?: boolean; ours?: boolean };

const rows: Row[] = Object.entries(models).map(([key, m], i) => ({
  key,
  ...(m as Omit<Row, "key" | "date">),
  date: `12/${String(1 + ((i * 7) % 18)).padStart(2, "0")}/2026 ${String(9 + ((i * 5) % 9)).padStart(2, "0")}:${String((i * 17) % 60).padStart(2, "0")}`,
}));
const cols: Col[] = [
  { id: "name", label: "Name" },
  { id: "triangles", label: "Triangles", num: true, ours: true },
  { id: "vertices", label: "Vertices", num: true, ours: true },
  { id: "dims", label: "3D Dimensions", ours: true },
  { id: "textures", label: "Textures", num: true, ours: true },
  { id: "animations", label: "Animations", num: true, ours: true },
  { id: "bytes", label: "Size", num: true },
];

const n = (v: number) => v.toLocaleString("en-US");
// Same formatting as the Explorer extension.
const dim = (v: number) => (Math.abs(v) >= 100 ? v.toFixed(0) : Math.abs(v) >= 10 ? v.toFixed(1) : v.toFixed(2));
const isGltf = (f: string) => /\.(glb|gltf)$/i.test(f);
const dims = (s: number[] | null, file?: string) => (s ? s.map(dim).join(" × ") + (file && isGltf(file) ? " m" : "") : "");
const bytes = (b: number) => {
  const units = ["bytes", "KB", "MB", "GB"];
  let v = b, u = 0;
  while (v >= 1000 && u < 3) { v /= 1024; u++; }
  return u ? `${v.toPrecision(3)} ${units[u]}` : `${b} bytes`;
};
const kb = (b: number) => `${n(Math.max(1, Math.ceil(b / 1024)))} KB`;
const type = (f: string) => `${f.split(".").pop()!.toUpperCase()} File`;

function value(r: Row, id: ColId) {
  if (id === "name") return r.file.toLowerCase();
  if (id === "dims") return r.size ? r.size[0] * r.size[1] * r.size[2] : 0;
  return r[id] as number;
}

// Fluent-style glyphs, drawn at 16 px.
const s = { fill: "none", stroke: "currentColor", strokeWidth: 1.1, strokeLinecap: "round", strokeLinejoin: "round", viewBox: "0 0 16 16", "aria-hidden": true } as const;
const G = {
  back: <svg {...s}><path d="M13 8H3m4-4L3 8l4 4" /></svg>,
  fwd: <svg {...s}><path d="M3 8h10M9 4l4 4-4 4" /></svg>,
  up: <svg {...s}><path d="M8 13V3M4 7l4-4 4 4" /></svg>,
  refresh: <svg {...s}><path d="M13 8a5 5 0 1 1-1.5-3.6M13 2.5v2.5h-2.5" /></svg>,
  chev: <svg {...s}><path d="m6 4 4 4-4 4" /></svg>,
  down: <svg {...s}><path d="m4 6 4 4 4-4" /></svg>,
  search: <svg {...s}><circle cx="9.5" cy="6.5" r="4" /><path d="M6.5 9.5 2.5 13.5" /></svg>,
  plus: <svg {...s}><circle cx="8" cy="8" r="6" /><path d="M8 5v6M5 8h6" /></svg>,
  cut: <svg {...s}><circle cx="4.5" cy="12" r="2" /><circle cx="11.5" cy="12" r="2" /><path d="M5.7 10.4 11 2.5M10.3 10.4 5 2.5" /></svg>,
  copy: <svg {...s}><rect x="5" y="5" width="8.5" height="9" rx="1.5" /><path d="M11 5V3.5A1.5 1.5 0 0 0 9.5 2H4A1.5 1.5 0 0 0 2.5 3.5v7A1.5 1.5 0 0 0 4 12h1" /></svg>,
  paste: <svg {...s}><rect x="3" y="3" width="10" height="11.5" rx="1.5" /><path d="M6 3V2h4v1" /></svg>,
  rename: <svg {...s}><rect x="1.5" y="5" width="13" height="6" rx="1" /><path d="M10.5 3v10M9 3h3M9 13h3" /></svg>,
  share: <svg {...s}><path d="M10 2.5 14 6l-4 3.5V7.5C6.5 7.5 4 9 2.5 12c.5-4 3-6.5 7.5-6.5Z" /></svg>,
  del: <svg {...s}><path d="M2.5 4h11M6 4V2.5h4V4M4 4l.7 9.5h6.6L12 4M6.8 6.5v4.5M9.2 6.5v4.5" /></svg>,
  sort: <svg {...s}><path d="M4.5 2.5v11M2 11l2.5 2.5L7 11M11.5 13.5v-11M9 5l2.5-2.5L14 5" /></svg>,
  view: <svg {...s}><rect x="2" y="3" width="12" height="10" rx="1.5" /><path d="M2 6.5h12M6 6.5V13" /></svg>,
  more: <svg {...s}><circle cx="3.5" cy="8" r=".6" fill="currentColor" /><circle cx="8" cy="8" r=".6" fill="currentColor" /><circle cx="12.5" cy="8" r=".6" fill="currentColor" /></svg>,
  details: <svg {...s}><rect x="2" y="2.5" width="12" height="11" rx="1.5" /><path d="M10 2.5v11" /></svg>,
  list: <svg {...s}><path d="M2.5 4h11M2.5 8h11M2.5 12h11" /></svg>,
  tiles: <svg {...s}><rect x="2.5" y="2.5" width="4.5" height="4.5" rx=".8" /><rect x="9" y="2.5" width="4.5" height="4.5" rx=".8" /><rect x="2.5" y="9" width="4.5" height="4.5" rx=".8" /><rect x="9" y="9" width="4.5" height="4.5" rx=".8" /></svg>,
  min: <svg {...s} viewBox="0 0 10 10"><path d="M0 5h10" /></svg>,
  max: <svg {...s} viewBox="0 0 10 10"><rect x=".5" y=".5" width="9" height="9" rx="1" /></svg>,
  close: <svg {...s} viewBox="0 0 10 10"><path d="m0 0 10 10M10 0 0 10" /></svg>,
};
const Folder = ({ c = "#f3c34c" }: { c?: string }) => (
  <svg viewBox="0 0 16 16" aria-hidden><path d="M1.5 4a1 1 0 0 1 1-1h3.6l1.4 1.4h6a1 1 0 0 1 1 1V12a1 1 0 0 1-1 1h-11a1 1 0 0 1-1-1Z" fill={c} /><path d="M1.5 6h13v6a1 1 0 0 1-1 1h-11a1 1 0 0 1-1-1Z" fill="#ffd96b" opacity={c === "#f3c34c" ? 1 : 0} /></svg>
);
// Windows shows the plain file icon in the details view; thumbnails only appear in the icon views.
const FileIcon = () => (
  <svg viewBox="0 0 16 16" aria-hidden><path d="M3 1.5h6.5L13 5v9.5H3Z" fill="#f5f5f5" /><path d="M9.5 1.5V5H13Z" fill="#b9b9b9" /></svg>
);
const Dot = ({ c, d }: { c: string; d: string }) => <svg viewBox="0 0 16 16" aria-hidden><path d={d} fill={c} /></svg>;
const nav: [React.ReactNode, string, boolean?][] = [
  [<Dot key="h" c="#e8a33a" d="M8 1.8 1.8 7v7h4.4V10h3.6v4h4.4V7Z" />, "Home"],
  [<Dot key="g" c="#4aa3f0" d="M2 3h12v10H2Zm2 8h8L9.5 7.5l-2 2.5-1.5-1.5Z" />, "Gallery"],
  [<Dot key="o" c="#3c8ce7" d="M4.5 13a3 3 0 0 1-.4-6 4.2 4.2 0 0 1 8 .6A2.8 2.8 0 0 1 12 13Z" />, "OneDrive"],
  [null, ""],
  [<Dot key="d" c="#4aa3f0" d="M1.5 2.5h13v9h-13ZM5 14h6" />, "Desktop"],
  [<Dot key="dl" c="#3fb56b" d="M7 1.5h2v7.5l2.5-2.5 1.4 1.4L8 12.8 3.1 7.9l1.4-1.4L7 9ZM2.5 13h11v1.5h-11Z" />, "Downloads"],
  [<Dot key="doc" c="#5b9bd5" d="M3.5 1.5h6l3 3v10h-9Z" />, "Documents"],
  [<Folder key="f" />, "3D models", true],
  [null, ""],
  [<Dot key="pc" c="#4aa3f0" d="M1.5 2.5h13v8.5h-13ZM6 13.5h4M8 11v2.5" />, "This PC"],
  [<Dot key="net" c="#4aa3f0" d="M8 1.5a6.5 6.5 0 1 0 0 13 6.5 6.5 0 0 0 0-13Zm0 0c-3 3-3 10 0 13m0-13c3 3 3 10 0 13M1.5 8h13" />, "Network"],
];

export function Explorer() {
  const [sort, setSort] = useState<{ id: ColId; desc: boolean }>({ id: "triangles", desc: true });
  const [view, setView] = useState<"icons" | "details">("icons");
  const [menu, setMenu] = useState<"sort" | "view" | null>(null);
  const [sel, setSel] = useState("zenit");
  const [tip, setTip] = useState<{ row: Row; x: number; y: number } | null>(null);
  const main = useRef<HTMLDivElement>(null);
  const timer = useRef(0);
  const before = useRef<Map<string, DOMRect>>(new Map());

  const sorted = useMemo(() => {
    const out = [...rows].sort((a, b) => {
      const x = value(a, sort.id), y = value(b, sort.id);
      return x < y ? -1 : x > y ? 1 : 0;
    });
    return sort.desc ? out.reverse() : out;
  }, [sort]);

  // Items glide to their new place when the order changes.
  const remember = () => {
    before.current = new Map([...(main.current?.querySelectorAll<HTMLElement>("[data-key]") ?? [])].map((el) => [el.dataset.key!, el.getBoundingClientRect()]));
  };
  useLayoutEffect(() => {
    if (!main.current || matchMedia("(prefers-reduced-motion: reduce)").matches) return;
    for (const el of main.current.querySelectorAll<HTMLElement>("[data-key]")) {
      const old = before.current.get(el.dataset.key!);
      if (!old) continue;
      const now = el.getBoundingClientRect();
      const dx = old.left - now.left, dy = old.top - now.top;
      if (dx || dy) el.animate([{ transform: `translate(${dx}px, ${dy}px)` }, { transform: "none" }], { duration: 420, easing: "cubic-bezier(.2,.7,.2,1)" });
    }
    before.current.clear();
  }, [sorted]);

  const by = (id: ColId, desc?: boolean) => {
    remember();
    setSort((s) => ({ id, desc: desc ?? (s.id === id ? !s.desc : id !== "name") }));
    setMenu(null);
  };
  // Windows shows the tooltip after a short rest, below the pointer.
  const hover = (row: Row) => (e: React.MouseEvent) => {
    const r = main.current!.getBoundingClientRect();
    const x = e.clientX - r.left, y = e.clientY - r.top + main.current!.scrollTop;
    clearTimeout(timer.current);
    if (tip?.row.key === row.key) return;
    setTip(null);
    timer.current = window.setTimeout(() => setTip({ row, x: Math.min(x + 4, r.width - 300), y: y + 20 }), 450);
  };
  const leave = () => { clearTimeout(timer.current); setTip(null); };
  const selected = rows.find((r) => r.key === sel);

  return (
    <div className="win" role="group" aria-label="Windows File Explorer with Frame3D thumbnails" onClick={() => setMenu(null)}>
      <div className="win-title">
        <div className="win-tab"><Folder /><span>3D models</span>{G.close}</div>
        <div className="win-plus">{G.plus}</div>
        <div className="win-ctl" aria-hidden><i>{G.min}</i><i>{G.max}</i><i>{G.close}</i></div>
      </div>
      <div className="win-addr">
        <i>{G.back}</i><i className="off">{G.fwd}</i><i>{G.up}</i><i>{G.refresh}</i>
        <div className="win-path">
          <Folder /> <span className="sep">{G.chev}</span> This PC <span className="sep">{G.chev}</span> Documents <span className="sep">{G.chev}</span> 3D models
        </div>
        <div className="win-search"><span>Search 3D models</span>{G.search}</div>
      </div>
      <div className="win-cmd">
        <i>{G.plus} New {G.down}</i>
        <span className="div" />
        <i className="ic">{G.cut}</i><i className="ic">{G.copy}</i><i className="ic dim">{G.paste}</i><i className="ic">{G.rename}</i><i className="ic wide">{G.share}</i><i className="ic">{G.del}</i>
        <span className="div" />
        <span className="win-menu">
          <button type="button" aria-expanded={menu === "sort"} onClick={(e) => { e.stopPropagation(); setMenu(menu === "sort" ? null : "sort"); }}>{G.sort} Sort {G.down}</button>
          {menu === "sort" && (
            <div className="win-pop" role="menu" onClick={(e) => e.stopPropagation()}>
              {cols.map((c) => (
                <button key={c.id} role="menuitemradio" aria-checked={sort.id === c.id} onClick={() => by(c.id, sort.id === c.id ? sort.desc : c.id !== "name")}>{c.label}</button>
              ))}
              <hr />
              <button role="menuitemradio" aria-checked={!sort.desc} onClick={() => by(sort.id, false)}>Ascending</button>
              <button role="menuitemradio" aria-checked={sort.desc} onClick={() => by(sort.id, true)}>Descending</button>
            </div>
          )}
        </span>
        <span className="win-menu">
          <button type="button" aria-expanded={menu === "view"} onClick={(e) => { e.stopPropagation(); setMenu(menu === "view" ? null : "view"); }}>{G.view} View {G.down}</button>
          {menu === "view" && (
            <div className="win-pop" role="menu" onClick={(e) => e.stopPropagation()}>
              <button role="menuitemradio" aria-checked={view === "icons"} onClick={() => { setView("icons"); setMenu(null); }}>{G.tiles} Large icons</button>
              <button role="menuitemradio" aria-checked={view === "details"} onClick={() => { setView("details"); setMenu(null); }}>{G.list} Details</button>
            </div>
          )}
        </span>
        <i className="ic">{G.more}</i>
        <i className="push wide">{G.details} Details</i>
      </div>
      <div className="win-body">
        <div className="win-nav" aria-hidden>
          {nav.map(([icon, label, on], i) => (label ? <div key={label} data-on={on || undefined}>{icon}{label}</div> : <hr key={i} />))}
        </div>
        <div className="win-main" ref={main} onMouseLeave={leave} onScroll={leave}>
          {view === "icons" ? (
            <div className="win-grid">
              {sorted.map((r) => (
                <div key={r.key} data-key={r.key} className="win-file" data-on={sel === r.key || undefined} onMouseMove={hover(r)} onClick={() => setSel(r.key)}>
                  <img src={`/renders/thumbs/${r.key}.webp`} alt="" width={96} height={96} loading="lazy" draggable={false} />
                  <span>{r.file}</span>
                </div>
              ))}
            </div>
          ) : (
            <table className="win-table">
              <thead>
                <tr>
                  {cols.map((c) => (
                    <th key={c.id} className={`${c.num ? "n" : ""}${c.ours ? " ours" : ""}`} aria-sort={sort.id === c.id ? (sort.desc ? "descending" : "ascending") : undefined}>
                      <button type="button" onClick={() => by(c.id)}>{sort.id === c.id && G.down}{c.label}</button>
                    </th>
                  ))}
                </tr>
              </thead>
              <tbody>
                {sorted.map((r) => (
                  <tr key={r.key} data-key={r.key} data-on={sel === r.key || undefined} onMouseMove={hover(r)} onClick={() => setSel(r.key)}>
                    <td><span><FileIcon />{r.file}</span></td>
                    <td className="n">{n(r.triangles)}</td>
                    <td className="n">{n(r.vertices)}</td>
                    <td>{dims(r.size, r.file)}</td>
                    <td className="n">{r.textures}</td>
                    <td className="n">{r.animations}</td>
                    <td className="n">{kb(r.bytes)}</td>
                  </tr>
                ))}
              </tbody>
            </table>
          )}
          {tip && (
            <div className="win-tip" role="tooltip" style={{ left: Math.max(8, tip.x), top: tip.y }}>
              Type: {type(tip.row.file)}<br />
              Triangles: {n(tip.row.triangles)}<br />
              {tip.row.size && <>3D Dimensions: {dims(tip.row.size, tip.row.file)}<br /></>}
              Size: {bytes(tip.row.bytes)}
            </div>
          )}
        </div>
      </div>
      <div className="win-status">
        <span>{rows.length} items</span>
        {selected && <><span className="sep" /><span>1 item selected {bytes(selected.bytes)}</span></>}
        <div className="win-views">
          <button type="button" aria-pressed={view === "details"} aria-label="Details" onClick={() => setView("details")}>{G.list}</button>
          <button type="button" aria-pressed={view === "icons"} aria-label="Large icons" onClick={() => setView("icons")}>{G.tiles}</button>
        </div>
      </div>
    </div>
  );
}
