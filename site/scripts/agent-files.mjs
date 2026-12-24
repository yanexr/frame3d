// Writes the plain-text files agents read: llms.txt, llms-full.txt, the skill and its discovery index, presets.json,
// one .md per docs page, and the search index. Runs before `next dev` and `next build`.

import { createHash } from "node:crypto";
import { mkdirSync, readFileSync, readdirSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { materialShapes, environments as environmentCatalog } from "../lib/catalog.ts";
import { site } from "../site.config.ts";
import { docs, docUrl, formats, mdUrl, nav, readDoc, styles, toMarkdown, views } from "../lib/content.ts";

const pub = join(process.cwd(), "public");
const repo = join(process.cwd(), "..");
const all = docs();
const write = (path, text) => writeFileSync(join(pub, path), text);

// One Markdown file per docs page.
rmSync(join(pub, "docs"), { recursive: true, force: true });
mkdirSync(join(pub, "docs"), { recursive: true });
for (const doc of all) write(mdUrl(doc.slug), toMarkdown(doc));

// presets.json: the same catalog `frame3d presets --json` prints.
const stems = (dir) => readdirSync(join(repo, "presets", dir)).filter((f) => f.endsWith(".json")).map((f) => f.slice(0, -5)).sort();
const environments = environmentCatalog.map(([name]) => name).sort();
const catalog = {
  version: site.version,
  input_formats: formats,
  output_formats: ["webp", "png", "jpg", "gif"],
  animated_formats: ["webp", "gif", "mp4", "webm"],
  defaults: { lighting: "neutral", style: "pbr", floor: "none", transparent: true,
    tone_mapper: "pbr-neutral", projection: "orthographic", azimuth: 35, elevation: 22 },
  material_shapes: materialShapes,
  scenes: stems("scenes"),
  lighting: stems("lighting"),
  motion: stems("motion"),
  views,
  styles,
  environments,
};
write("presets.json", JSON.stringify(catalog, null, 2) + "\n");

// The skill from the repository, unchanged, plus the index that `npx skills add https://<domain>` reads:
// https://github.com/cloudflare/agent-skills-discovery-rfc (draft 0.2.0). The digest is of the exact bytes served.
const skill = readFileSync(join(repo, "skills/frame3d/SKILL.md"), "utf8").replace(/\r\n/g, "\n");
const skillDir = ".well-known/agent-skills";
mkdirSync(join(pub, skillDir, "frame3d"), { recursive: true });
write(`${skillDir}/frame3d/SKILL.md`, skill);
write(`${skillDir}/index.json`, JSON.stringify({
  $schema: "https://schemas.agentskills.io/discovery/0.2.0/schema.json",
  skills: [{
    name: "frame3d",
    type: "skill-md",
    description: skill.match(/^description: (.+)$/m)[1],
    url: `/${skillDir}/frame3d/SKILL.md`,
    digest: `sha256:${createHash("sha256").update(skill).digest("hex")}`,
  }],
}, null, 2) + "\n");

// llms.txt: short index, following https://llmstxt.org
const links = nav
  .map((g) => `## ${g.title}\n\n` + g.items.map((s) => readDoc(s)).map((d) => `- [${d.title}](${site.url}${mdUrl(d.slug)}): ${d.description}`).join("\n"))
  .join("\n\n");
write(
  "llms.txt",
  `# ${site.name}

> ${site.description}

Version ${site.version}. Open source (MIT). Runs on Windows, Linux, and macOS (Apple Silicon), on a GPU or CPU only.

## Install

- Windows installer (CLI, C library, and File Explorer thumbnails): ${site.download("Frame3D-Setup-windows-x64.exe")}
- Windows portable ZIP: ${site.download("frame3d-windows-x64.zip")}
- Linux x64 bundle: ${site.download("frame3d-linux-x64.tar.gz")}
- Linux arm64 bundle: ${site.download("frame3d-linux-arm64.tar.gz")}
- macOS Apple Silicon bundle: ${site.download("frame3d-macos-arm64.tar.gz")}
- Docker, CPU only: \`docker run --rm -v "$PWD:/work" -w /work ${site.image}:cpu render model.glb -o model.webp\`
- Checksums: ${site.download("SHA256SUMS.txt")}

## Common commands

\`\`\`sh
frame3d render model.glb -o model.webp                      # default neutral cutout
frame3d render model.glb --preset gallery --size 1024 -o a.webp
frame3d render model.glb --preset product --transparent -o cutout.png
frame3d render model.glb --motion turntable --frames 24 --fps 24 -o spin.webp
frame3d render model.glb --inspect-sheet -o check.png       # PBR, clay, clay-wire, normals
frame3d render model.glb --data-pack --output-dir pack      # RGB, depth, normals, part-id, camera.json
frame3d inspect model.glb --json                            # metadata, no GPU
frame3d convert model.fbx -o model.glb                      # convert to self-contained GLB
frame3d presets --json                                      # every valid preset, style, and view
frame3d batch < jobs.jsonl                                  # one JSON job per line
frame3d serve --port 8080                                   # native HTTP API
\`\`\`

${links}

## Machine-readable

- [All docs in one file](${site.url}/llms-full.txt)
- [Skill file](${site.url}/${skillDir}/frame3d/SKILL.md): the most common tasks in about 800 tokens
- [Preset catalog](${site.url}/presets.json): same as \`frame3d presets --json\`
- HTTP server schema: \`GET /openapi.json\` on a running \`${site.image}:server\` container
- [Source code](${site.github})
`,
);

// llms-full.txt: every page, in reading order.
write(
  "llms-full.txt",
  `# ${site.name} documentation\n\n> ${site.description}\n\nSource: ${site.url}/docs/ · Version ${site.version}\n\n` +
    all.map((d) => toMarkdown(d).replace(/^# /, "# ").replace(/\n## /g, "\n## ")).join("\n---\n\n"),
);

// search.json: docs split at h2 headings.
const slug = (t) => t.toLowerCase().replace(/[`*]/g, "").replace(/[^a-z0-9]+/g, "-").replace(/^-|-$/g, "");
const plain = (md) =>
  md
    .replace(/```\w*\n?/g, " ") // keep code, drop fences
    .replace(/!?\[([^\]]*)\]\([^)]*\)/g, "$1")
    .replace(/^\s*([-*]|\d+\.)\s/gm, " ")
    .replace(/\|?\s*-{3,}:?\s*/g, " ")
    .replace(/[`*_>|#]/g, " ")
    .replace(/\s+/g, " ")
    .trim();
const index = [];
for (const d of all) {
  const parts = ("\n" + d.body).split(/\n## /);
  index.push({ title: d.title, section: "", url: docUrl(d.slug), text: plain(d.description + " " + parts[0]) });
  for (const part of parts.slice(1)) {
    const [heading, ...rest] = part.split("\n");
    index.push({ title: d.title, section: heading, url: `${docUrl(d.slug)}#${slug(heading)}`, text: plain(rest.join("\n")) });
  }
}
for (const [title, url, text] of [
  ["Download", "/download/", "Windows installer portable zip Linux x64 arm64 macOS Apple Silicon Docker images Python wheels checksums"],
  ["Presets", "/presets/", "Scene presets surface styles views lighting motion environments skybox gallery material previews"],
  ["Benchmarks", "/benchmarks/", "Render time GPU CPU Docker image size F3D Three.js Blender comparison"],
]) index.push({ title, section: "", url, text });
write("search.json", JSON.stringify(index));

console.log(`agent files: ${all.length} docs, ${index.length} search entries`);
