"use client";

import Link from "next/link";
import { usePathname } from "next/navigation";
import { useEffect, useRef, useState } from "react";
import { Chevron, Sidebar } from "./icons";

type Group = { title: string; items: { href: string; title: string }[] };

/** Marks a scroll box with data-up / data-down while there is more to scroll that way; the CSS fades that edge. */
function useEdgeFade(ref: React.RefObject<HTMLElement | null>) {
  useEffect(() => {
    const el = ref.current;
    if (!el) return;
    const update = () => {
      el.toggleAttribute("data-up", el.scrollTop > 1);
      el.toggleAttribute("data-down", el.scrollTop + el.clientHeight < el.scrollHeight - 1);
    };
    update();
    el.addEventListener("scroll", update, { passive: true });
    const ro = new ResizeObserver(update);
    ro.observe(el);
    return () => { el.removeEventListener("scroll", update); ro.disconnect(); };
  }, [ref]);
}

export function DocNav({ groups }: { groups: Group[] }) {
  const path = usePathname();
  const [open, setOpen] = useState(false);
  const side = useRef<HTMLElement>(null);
  useEdgeFade(side);
  const current = groups.flatMap((g) => g.items).find((i) => i.href === path);
  useEffect(() => setOpen(false), [path]);
  useEffect(() => {
    document.body.style.overflow = open ? "hidden" : "";
    return () => { document.body.style.overflow = ""; };
  }, [open]);
  // Keep the current page in view when the sidebar is longer than the screen.
  useEffect(() => {
    side.current?.querySelector<HTMLElement>("[aria-current]")?.scrollIntoView({ block: "nearest" });
  }, [path]);

  return (
    <>
      <div className="doc-bar">
        <button type="button" onClick={() => setOpen(!open)} aria-expanded={open} aria-controls="docs-nav">
          <Sidebar width={17} height={17} /> Menu
        </button>
        {current && <><Chevron width={14} height={14} className="faint" /><span>{current.title}</span></>}
      </div>
      <nav id="docs-nav" ref={side} className={`side${open ? " open" : ""}`} aria-label="Docs">
        {groups.map((g) => (
          <section key={g.title}>
            <h4>{g.title}</h4>
            <ul>
              {g.items.map((i) => (
                <li key={i.href}>
                  <Link href={i.href} aria-current={i.href === path ? "page" : undefined}>{i.title}</Link>
                </li>
              ))}
            </ul>
          </section>
        ))}
      </nav>
    </>
  );
}

/** The headings of the page. The current one is the last heading above the top quarter of the screen. */
export function Toc({ items, edit }: { items: { id: string; text: string }[]; edit: string }) {
  const [active, setActive] = useState(items[0]?.id ?? "");
  const box = useRef<HTMLElement>(null);
  useEdgeFade(box);
  useEffect(() => {
    const els = items.map((i) => document.getElementById(i.id)).filter((e): e is HTMLElement => !!e);
    const update = () => {
      const line = window.innerHeight * 0.25;
      let id = els[0]?.id ?? "";
      for (const el of els) if (el.getBoundingClientRect().top <= line) id = el.id;
      if (window.innerHeight + window.scrollY >= document.documentElement.scrollHeight - 2) id = els.at(-1)?.id ?? id;
      setActive(id);
    };
    update();
    window.addEventListener("scroll", update, { passive: true });
    return () => window.removeEventListener("scroll", update);
  }, [items]);

  return (
    <aside ref={box} className="toc" aria-label="On this page">
      {items.length > 1 && (
        <>
          <h4>On this page</h4>
          <ul>
            {items.map((i) => (
              <li key={i.id}><a href={`#${i.id}`} data-on={i.id === active || undefined}>{i.text}</a></li>
            ))}
          </ul>
        </>
      )}
      <a className="edit" href={edit}>Edit this page on GitHub</a>
    </aside>
  );
}
