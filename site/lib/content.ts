// Docs content shared by the Next.js pages and scripts/agent-files.mjs (plain Node can import this file).
import { readFileSync } from "node:fs";
import { join } from "node:path";
import { styles as styleCatalog, views as viewCatalog } from "./catalog.ts";
import { site } from "../site.config.ts";

export const nav = [
  { title: "Getting started", items: ["index", "install", "desktop", "cli", "convert"] },
  { title: "Rendering", items: ["presets", "lighting", "camera", "materials", "output", "turntable"] },
  { title: "Servers & automation", items: ["batch", "http", "docker", "agents"] },
  { title: "Libraries", items: ["python", "node", "c"] },
  { title: "Reference", items: ["cli-reference", "formats"] },
];

// `seo` is the browser and search title, `short` the sidebar label. Both fall back to `title`.
export type Doc = { slug: string; title: string; seo: string; short: string; description: string; body: string };

export const docUrl = (slug: string) => (slug === "index" ? "/docs/" : `/docs/${slug}/`);
export const mdUrl = (slug: string) => `/docs/${slug}.md`;

const dir = join(process.cwd(), "content/docs");

export function expand(text: string) {
  return text
    .replaceAll("{{image}}", site.image)
    .replaceAll("{{url}}", site.url)
    .replaceAll("{{github}}", site.github)
    .replaceAll("{{releases}}", site.releases)
    .replace(/\{\{download:([^}]+)\}\}/g, (_, asset: string) => site.download(asset));
}

export function readDoc(slug: string): Doc {
  const raw = readFileSync(join(dir, `${slug}.md`), "utf8").replace(/\r\n/g, "\n");
  const match = raw.match(/^---\n([\s\S]*?)\n---\n/);
  const meta: Record<string, string> = {};
  for (const line of (match?.[1] ?? "").split("\n")) {
    const i = line.indexOf(":");
    if (i > 0) meta[line.slice(0, i).trim()] = line.slice(i + 1).trim();
  }
  const title = meta.title ?? slug;
  return { slug, title, seo: meta.seo ?? title, short: meta.short ?? title, description: meta.description ?? "", body: expand(raw.slice(match?.[0].length ?? 0)).trim() };
}

export const docs = (): Doc[] => nav.flatMap((g) => g.items).map(readDoc);

export function toMarkdown(doc: Doc) {
  return `# ${doc.title}\n\n> ${doc.description}\n\n${doc.body}\n`;
}

// Same lists `frame3d presets --json` prints; presets on disk are read from ../presets.
export const styles = styleCatalog.map(([name]) => name);
export const views = viewCatalog.map(([name]) => name);
export const formats = [".glb", ".gltf", ".obj", ".fbx", ".stl", ".ply", ".3mf", ".usdz", ".usd", ".usda", ".usdc"];
