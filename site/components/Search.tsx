"use client";

import { useRouter } from "next/navigation";
import { useEffect, useMemo, useRef, useState } from "react";

type Entry = { title: string; section: string; url: string; text: string };
let cache: Promise<Entry[]> | null = null;

// A short piece of text around the first matching term.
function snippet(text: string, terms: string[]) {
  const lower = text.toLowerCase();
  const at = Math.min(...terms.map((t) => lower.indexOf(t)).filter((i) => i >= 0), Infinity);
  if (!terms.length || at === Infinity || at < 60) return text.slice(0, 140);
  return "…" + text.slice(at - 40, at + 100);
}

// Wraps every occurrence of the search terms in <mark>.
function highlight(text: string, terms: string[]) {
  if (!terms.length) return text;
  const re = new RegExp(`(${terms.map((t) => t.replace(/[.*+?^${}()|[\]\\]/g, "\\$&")).join("|")})`, "gi");
  return text.split(re).map((part, i) => (i % 2 ? <mark key={i}>{part}</mark> : part));
}

export function Search({ open, onClose }: { open: boolean; onClose: () => void }) {
  const dialog = useRef<HTMLDialogElement>(null);
  const router = useRouter();
  const [entries, setEntries] = useState<Entry[]>([]);
  const [q, setQ] = useState("");
  const [active, setActive] = useState(0);

  useEffect(() => {
    const d = dialog.current;
    if (!d) return;
    if (open && !d.open) {
      d.showModal();
      cache ??= fetch("/search.json").then((r) => r.json());
      cache.then(setEntries).catch(() => {});
    } else if (!open && d.open) d.close();
  }, [open]);

  const terms = useMemo(() => q.toLowerCase().split(/\s+/).filter(Boolean), [q]);
  const results = useMemo(() => {
    if (!terms.length) return entries.filter((e) => !e.section).slice(0, 8);
    return entries
      .map((e) => {
        const head = `${e.title} ${e.section}`.toLowerCase();
        const body = e.text.toLowerCase();
        let score = 0;
        for (const t of terms) {
          if (head.includes(t)) score += 10;
          else if (body.includes(t)) score += 2;
          else return null;
        }
        return { e, score: score - (e.section ? 1 : 0) };
      })
      .filter((r): r is { e: Entry; score: number } => r !== null)
      .sort((a, b) => b.score - a.score)
      .slice(0, 12)
      .map((r) => r.e);
  }, [terms, entries]);

  useEffect(() => setActive(0), [q]);

  const go = (url: string) => {
    onClose();
    setQ("");
    router.push(url);
  };

  return (
    <dialog ref={dialog} className="search-dlg" onClose={onClose} onClick={(e) => e.target === dialog.current && onClose()} aria-label="Search">
      <div className="search-box">
        <input
          autoFocus
          value={q}
          onChange={(e) => setQ(e.target.value)}
          placeholder="Search the docs"
          aria-label="Search the docs"
          onKeyDown={(e) => {
            if (e.key === "ArrowDown") { e.preventDefault(); setActive((a) => Math.min(a + 1, results.length - 1)); }
            if (e.key === "ArrowUp") { e.preventDefault(); setActive((a) => Math.max(a - 1, 0)); }
            if (e.key === "Enter" && results[active]) go(results[active].url);
          }}
        />
        {results.length ? (
          <ul>
            {results.map((r, i) => (
              <li key={r.url} data-active={i === active || undefined} onMouseEnter={() => setActive(i)}>
                <a href={r.url} onClick={(e) => { e.preventDefault(); go(r.url); }}>
                  <b>{highlight(r.section ? `${r.title} › ${r.section}` : r.title, terms)}</b>
                  <span>{highlight(snippet(r.text, terms), terms)}</span>
                </a>
              </li>
            ))}
          </ul>
        ) : (
          <p className="empty">{entries.length ? `Nothing found for “${q}”.` : "Loading…"}</p>
        )}
      </div>
    </dialog>
  );
}
