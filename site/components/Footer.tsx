"use client";

import Link from "next/link";
import { usePathname } from "next/navigation";
import { FootMark } from "./FootMark";
import { site } from "@/site.config.ts";

const links: [string, string][] = [
  ["Download", "/download/"],
  ["Docs", "/docs/"],
  ["Presets", "/presets/"],
  ["Benchmarks", "/benchmarks/"],
  ["GitHub", site.github],
  ["Releases", site.releases],
  ["License", `${site.github}/blob/main/LICENSE`],
];

function FooterNav() {
  return (
    <nav aria-label="Footer">
      {links.map(([label, href]) => (href.startsWith("/") ? <Link key={label} href={href}>{label}</Link> : <a key={label} href={href}>{label}</a>))}
    </nav>
  );
}

export function Footer() {
  const path = usePathname();
  if (path.startsWith("/docs")) return null;
  return (
    <footer className="foot">
      <div className="wrap">
        <FooterNav />
        <FootMark />
      </div>
    </footer>
  );
}

export function DocFooter() {
  return (
    <footer className="foot doc-foot">
      <FooterNav />
    </footer>
  );
}
