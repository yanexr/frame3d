---
title: Node.js
seo: Render 3D models in Node.js
description: Promise-based worker pool for Node.js and TypeScript built on frame3d batch.
---

The Node.js package manages one or more persistent `frame3d batch` worker processes and dispatches render, inspect, and convert jobs across them. It is a single ES module with TypeScript definitions and zero external dependencies.

Requires Node.js 18 or newer and the `frame3d` executable from a [release](/docs/install/).

## Install

Install from a local checkout or copy `bindings/node` from the repository into your project:

```sh
npm install ./frame3d/bindings/node
```

## Usage

```ts
import { Frame3DPool } from "frame3d";

const pool = new Frame3DPool({ workers: 2 });

const meta = await pool.inspect("chair.glb", { fast: true });
console.log(meta.info.stats);

await pool.convert({ input: "chair.fbx", output: "chair.glb", force: true });

const result = await pool.render({
  input: "chair.glb",
  output: "chair.webp",
  size: 512,
  preset: "gallery",
});
console.log(result.outputs, result.device, result.elapsed_ms);

await pool.close();
```

`pool.render` accepts the full set of [batch job fields](/docs/batch/#render-fields) with TypeScript autocompletion. Each worker keeps its most recently loaded model and prefiltered environments in memory.

## Parallel rendering

```ts
const angles = [0, 45, 90, 135, 180, 225, 270, 315];
await Promise.all(
  angles.map((azimuth) =>
    pool.render({ input: "chair.glb", output: `chair-${azimuth}.webp`, azimuth, size: 512 })
  )
);
```

## Pool options

| Option | Default | Meaning |
| --- | --- | --- |
| `binary` | `FRAME3D_BIN` or `"frame3d"` | Path to the `frame3d` executable |
| `workers` | `1` | Number of persistent `frame3d batch` processes |
| `device` | `"auto"` | `"auto"`, `"gpu"`, or `"cpu"` |
| `maxTextureSize` | `0` | Cap decoded texture edge in pixels (`0` = adapter default) |
| `timeoutMs` | `30000` | Per-job timeout in milliseconds (can also be overridden per call) |
| `env` | | Additional environment variables for worker processes |

A failed job rejects with `Frame3DError` without terminating the worker.
