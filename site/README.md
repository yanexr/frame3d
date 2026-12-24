# Frame3D website

A static Next.js site: landing page, download, presets, benchmarks and the docs. No template, no CSS framework, one stylesheet in `app/globals.css`.

```sh
npm install
npm run dev     # http://localhost:3000
npm run build   # static site in out/
```

Change the domain, owner, repository or version in `site.config.ts`. Everything else reads from there.

## Content

- Docs are Markdown in `content/docs/`. The sidebar order is `nav` in `lib/content.ts`. `{{image}}`, `{{github}}`, `{{releases}}`, `{{url}}` and `{{download:<asset>}}` are replaced at build time.
- Preset names and descriptions shown on the site are in `lib/catalog.ts`.
- Benchmark numbers are in `lib/bench.ts`, copied from the README tables in the repository root.

## Files for agents

`scripts/agent-files.mjs` runs before `dev` and `build` and writes these into `public/`:

| File | Content |
| --- | --- |
| `llms.txt` | Index in the llmstxt.org format |
| `llms-full.txt` | All docs in one file |
| `docs/<page>.md` | Each docs page as Markdown |
| `.well-known/agent-skills/` | `../skills/frame3d/SKILL.md` and its discovery index |
| `presets.json` | Presets read from `../presets` and `../environments` |
| `search.json` | Index for the search dialog |

They are generated, so they are not committed.

## Search and share cards

`pageMeta` in `lib/seo.ts` sets the title, description, canonical URL and share card of a page. Docs pages take theirs from the front matter: `title` is the heading, `seo` the search title, `short` the sidebar label.

`npm run assets` rewrites `og.jpg`, `favicon.ico`, `apple-touch-icon.png` and `renders/pack/rgb.webp`. These are committed.

## Renders

Every image in `public/renders/` was rendered by Frame3D from the CC0 models in `../../example-3d-models`. To render them again:

```sh
# with Docker (default image ghcr.io/yanexr/frame3d:cpu)
npm run render

# with a local build, or only some images, or overwriting existing files
FRAME3D_BIN=../build/frame3d npm run render
npm run render -- catalog --force
npm run render -- hero --force
```

Use a v2 build that includes `orbit-grid`. Edit `turntable` in `lib/catalog.ts` to change the ring elevations or number of frames. The script renders one grid at each resolution and renames the numbered frames to preserve the angle URLs.

`MODELS` sets the model folder. The script also writes the model statistics used by the Explorer demo to `lib/models.json`. The comparison slider reads the original PNG passes from `renders/pack/`, and a WebP copy of the colour image. The colour preview uses the same camera.

## Deploy

`out/` is plain static files with trailing-slash URLs (`/docs/cli/index.html`). It works on any static host. On Vercel, import the repository, set the root directory to `site`, and keep the defaults. `vercel.json` adds the headers and serves the Markdown version of a docs page to clients that ask for `text/markdown`.
