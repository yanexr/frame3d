"use client";

import { useEffect, useState } from "react";
import { Download } from "./icons";
import { site } from "@/site.config.ts";

type OS = "windows" | "linux" | "macos" | "other";

function detectOS(): OS {
  const nav = navigator as Navigator & { userAgentData?: { platform?: string } };
  const p = `${nav.userAgentData?.platform ?? ""} ${navigator.platform} ${navigator.userAgent}`.toLowerCase();
  if (p.includes("win")) return "windows";
  if (p.includes("mac")) return "macos";
  if (p.includes("linux") && !p.includes("android")) return "linux";
  return "other";
}

const Cmd = ({ text }: { text: string }) => (
  <div className="cmd" style={{ marginTop: 12 }}>
    <code>{text}</code>
    <button type="button" className="copy icon-btn" data-copy={text} aria-label="Copy command">
      <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" strokeWidth="1.6" strokeLinecap="round" strokeLinejoin="round" aria-hidden><rect x="8.5" y="8.5" width="11" height="11" rx="2" /><path d="M15.5 8.5V6a1.5 1.5 0 0 0-1.5-1.5H6A1.5 1.5 0 0 0 4.5 6v8A1.5 1.5 0 0 0 6 15.5h2.5" /></svg>
    </button>
  </div>
);

/** Windows, Linux, macOS, and Docker downloads, highlighting the visitor's platform. */
export function DownloadList({ full = false }: { full?: boolean }) {
  const [os, setOS] = useState<OS | null>(null);
  useEffect(() => setOS(detectOS()), []);

  // Only the visitor's own system gets the filled button.
  const btn = (name: OS) => (os === name ? "btn primary" : "btn");

  const items = [
    {
      os: "windows",
      title: "Windows",
      text: "64-bit installer with the CLI, C library, File Explorer 3D thumbnails, and five sortable model columns.",
      more: full && <p style={{ marginTop: 8 }}>The portable ZIP requires no installer. Run <code>Install-Thumbnails.bat</code> inside it to enable per-user thumbnails without administrator rights.</p>,
      actions: (
        <>
          <a className={btn("windows")} href={site.download("Frame3D-Setup-windows-x64.exe")}><Download /> Installer .exe</a>
          {full && <a className="btn" href={site.download("frame3d-windows-x64.zip")}>Portable .zip</a>}
        </>
      ),
    },
    {
      os: "linux",
      title: "Linux",
      text: "CLI, libframe3d.so, C header, presets, and a thumbnailer for GNOME Files, Dolphin, Nemo, and Thunar.",
      more: full && <Cmd text="tar -xzf frame3d-linux-x64.tar.gz && ./frame3d-linux-x64/install-thumbnailer.sh" />,
      actions: (
        <>
          <a className={btn("linux")} href={site.download("frame3d-linux-x64.tar.gz")}><Download /> x64 .tar.gz</a>
          {full && <a className="btn" href={site.download("frame3d-linux-arm64.tar.gz")}>arm64 .tar.gz</a>}
        </>
      ),
    },
    {
      os: "macos",
      title: "macOS",
      text: "Apple Silicon archive with native Metal rendering, CLI, libframe3d.dylib, C header, and presets.",
      more: full && <Cmd text="tar -xzf frame3d-macos-arm64.tar.gz" />,
      actions: <a className={btn("macos")} href={site.download("frame3d-macos-arm64.tar.gz")}><Download /> Apple Silicon .tar.gz</a>,
    },
    {
      os: "other",
      title: "Docker",
      text: "CPU, GPU, and HTTP server container images for Linux servers, CI pipelines, and Intel Macs.",
      more: <Cmd text={`docker pull ${site.image}:cpu`} />,
      actions: null,
    },
  ];

  return (
    <div className="get">
      {items.map((i) => (
        <div className="get-row" key={i.title}>
          <h3>{i.title} {os === i.os && <span className="you">your system</span>}</h3>
          <div style={{ minWidth: 0 }}>
            <p>{i.text}</p>
            {i.more}
          </div>
          <div className="row">{i.actions}</div>
        </div>
      ))}
    </div>
  );
}
