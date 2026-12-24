---
title: AI agents
seo: Frame3D for AI agents
description: A skill file, plain-text docs, and structured JSON output for AI agents and automated tools.
---

## Install the skill

The [skill file]({{github}}/blob/main/skills/frame3d/SKILL.md) covers inspecting, rendering, converting, and batch jobs.

```sh
npx skills add yanexr/frame3d
```

Or copy it by hand, here for Claude Code:

```sh
mkdir -p .claude/skills/frame3d
curl -fsSL {{url}}/.well-known/agent-skills/frame3d/SKILL.md -o .claude/skills/frame3d/SKILL.md
```

## Plain-text docs

Every docs page is also available as Markdown: replace the trailing slash with `.md`, as in [`/docs/cli.md`]({{url}}/docs/cli.md).

| URL | Contents |
| --- | --- |
| [`/llms.txt`]({{url}}/llms.txt) | Install links, common commands, and a list of all pages |
| [`/llms-full.txt`]({{url}}/llms-full.txt) | All pages in one file |
| [`/presets.json`]({{url}}/presets.json) | Names of all presets, styles, views, motions, and formats |

## Structured output

These run without starting the renderer:

```sh
frame3d presets --json
frame3d inspect model.glb --json
frame3d inspect model.glb --fast --json
```

`render` and `convert` also accept `--json`. [Batch mode](/docs/batch/) answers with one JSON line per job, and the [HTTP server](/docs/http/) describes itself at `GET /openapi.json`.

## Untrusted files

Frame3D treats 3D files and archives as untrusted input. It runs no embedded scripts, makes no network requests while rendering, limits file size and dimensions, and does not replace existing files unless `--force` is set.
