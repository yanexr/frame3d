# frame3d

High-throughput Node.js and TypeScript client for **Frame3D 2.0**, a fast, self-contained headless 3D renderer for GLB, glTF, OBJ, FBX, STL, PLY, 3MF, and USD.

`Frame3DPool` manages persistent `frame3d batch` worker processes with zero external npm dependencies and full TypeScript definitions.

## Requirements

- Node.js 18+
- The `frame3d` executable on `PATH` (or passed via `{ binary }` / `FRAME3D_BIN`). Download prebuilt binaries for Windows, Linux, or macOS from [GitHub Releases](https://github.com/yanexr/frame3d/releases/latest).

## Install

```sh
npm install frame3d
```

## Quick start

```ts
import { Frame3DPool } from "frame3d";

const pool = new Frame3DPool({ workers: 2 });

// Inspect metadata (header-first fast mode)
const meta = await pool.inspect("chair.glb", { fast: true });
console.log(meta.info.stats);

// Convert any supported 3D format to a self-contained GLB
await pool.convert({ input: "chair.fbx", output: "chair.glb", force: true });

// Render with a built-in scene preset
const result = await pool.render({
  input: "chair.glb",
  output: "chair.webp",
  size: 512,
  preset: "gallery",
});
console.log(result.outputs, result.device, result.elapsed_ms);

await pool.close();
```

## Parallel rendering

```ts
const angles = [0, 45, 90, 135, 180, 225, 270, 315];
await Promise.all(
  angles.map((azimuth) =>
    pool.render({
      input: "chair.glb",
      output: `chair-${azimuth}.webp`,
      azimuth,
      size: 512,
    })
  )
);
```

## Pool options

| Option | Default | Description |
| --- | --- | --- |
| `binary` | `FRAME3D_BIN` or `"frame3d"` | Path to the `frame3d` executable |
| `workers` | `1` | Number of persistent `frame3d batch` workers |
| `device` | `"auto"` | `"auto"`, `"gpu"`, or `"cpu"` |
| `maxTextureSize` | `0` | Cap decoded texture resolution (`0` = adapter default) |
| `timeoutMs` | `120000` | Per-job timeout in milliseconds |
| `env` | `{}` | Extra environment variables for worker processes |

## Documentation

Full documentation, presets, and examples: [frame3d.dev/docs/node](https://frame3d.dev/docs/node/)

## License

MIT
