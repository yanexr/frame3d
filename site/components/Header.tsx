"use client";

import Link from "next/link";
import { usePathname } from "next/navigation";
import { useEffect, useState } from "react";
import { Close, GitHub, Menu, Moon, Search as SearchIcon, Sun } from "./icons";
import { Search } from "./Search";
import { LiveMark } from "./LiveMark";
import { site } from "@/site.config.ts";

const links = [
  { href: "/download/", label: "Download" },
  { href: "/docs/", label: "Docs" },
  { href: "/presets/", label: "Presets" },
  { href: "/benchmarks/", label: "Benchmarks" },
];

export function Header() {
  const path = usePathname();
  const [open, setOpen] = useState(false);
  const [search, setSearch] = useState(false);
  const [light, setLight] = useState(false);

  useEffect(() => setLight(document.documentElement.dataset.theme === "light"), []);
  useEffect(() => {
    document.querySelector('meta[name="theme-color"]')?.setAttribute("content", light ? "#fafaf9" : "#0a0a0b");
  }, [light, path]);
  useEffect(() => setOpen(false), [path]);
  useEffect(() => {
    const onKey = (e: KeyboardEvent) => {
      const typing = e.target instanceof HTMLElement && e.target.closest("input, textarea, [contenteditable]");
      if ((e.key === "k" && (e.metaKey || e.ctrlKey)) || (e.key === "/" && !typing)) {
        e.preventDefault();
        setSearch(true);
      }
    };
    window.addEventListener("keydown", onKey);
    return () => window.removeEventListener("keydown", onKey);
  }, []);

  const toggleTheme = () => {
    const next = !light;
    setLight(next);
    document.documentElement.dataset.theme = next ? "light" : "dark";
    try { localStorage.setItem("theme", next ? "light" : "dark"); } catch {}
  };

  return (
    <header className={`top${path.startsWith("/presets") ? " solid" : ""}`}>
      <div className={`wrap top-in${path.startsWith("/docs") ? " wide" : ""}`}>
        <Link href="/" className="brand" aria-label="Frame3D home">
          <LiveMark /> Frame3D
        </Link>
        <nav className={`nav${open ? " open" : ""}`} aria-label="Main">
          {links.map((l) => (
            <Link key={l.href} href={l.href} aria-current={path.startsWith(l.href) ? "page" : undefined}>
              {l.label}
            </Link>
          ))}
        </nav>
        <div className="tools">
          <button className="search-btn" onClick={() => setSearch(true)} aria-label="Search docs">
            <SearchIcon /> <span>Search</span> <kbd>Ctrl K</kbd>
          </button>
          <a className="icon-btn" href={site.github} aria-label="Frame3D on GitHub"><GitHub /></a>
          <button className="icon-btn" onClick={toggleTheme} aria-label={light ? "Use dark theme" : "Use light theme"}>
            {light ? <Moon /> : <Sun />}
          </button>
          <button className="icon-btn menu-btn" onClick={() => setOpen(!open)} aria-expanded={open} aria-label="Menu">
            {open ? <Close /> : <Menu />}
          </button>
        </div>
      </div>
      <Search open={search} onClose={() => setSearch(false)} />
    </header>
  );
}
