import assert from "node:assert/strict";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import test from "node:test";
import { Frame3DError, Frame3DPool } from "./index.mjs";

const BIN = process.env.FRAME3D_BIN || "/build/frame3d";

test("Frame3DPool inspect, render, and error recovery", { skip: !fs.existsSync(BIN) }, async () => {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), "frame3d-node-"));
  const stl = path.join(dir, "tri.stl");
  fs.writeFileSync(
    stl,
    "solid tri\nfacet normal 0 0 1\n  outer loop\n    vertex 0 0 0\n    vertex 1 0 0\n    vertex 0 1 0\n  endloop\nendfacet\nendsolid tri\n"
  );
  const pool = new Frame3DPool({ binary: BIN, workers: 1, device: "auto" });
  try {
    const meta = await pool.inspect(stl);
    assert.equal(meta.ok, true);
    assert.equal(meta.info.format, "stl");

    const out = path.join(dir, "tri.webp");
    const res = await pool.render({ input: stl, output: out, size: 64, transparent: true });
    assert.equal(res.ok, true);
    assert.ok(res.device === "cpu" || res.device === "gpu");
    assert.ok(fs.existsSync(out));

    await assert.rejects(() => pool.inspect(path.join(dir, "missing.glb")), Frame3DError);

    // Worker stays healthy after a failed job
    const out2 = path.join(dir, "tri2.png");
    const res2 = await pool.render({ input: stl, output: out2, size: 64, style: "clay" });
    assert.equal(res2.ok, true);
    assert.ok(fs.existsSync(out2));

    // Convert STL -> GLB and fast-inspect
    const outGlb = path.join(dir, "tri.glb");
    const conv = await pool.convert({ input: stl, output: outGlb, force: true });
    assert.equal(conv.ok, true);
    assert.ok(conv.bytes > 100);
    const fastMeta = await pool.inspect(outGlb, { fast: true });
    assert.equal(fastMeta.ok, true);
    assert.equal(fastMeta.info.format, "glb");
  } finally {
    await pool.close();
    fs.rmSync(dir, { recursive: true, force: true });
  }
});

test("Frame3DPool missing binary rejects with Frame3DError without crashing", async () => {
  const pool = new Frame3DPool({ binary: "/nonexistent/frame3d-missing-bin", workers: 1 });
  try {
    await assert.rejects(() => pool.inspect("anything.glb"), Frame3DError);
    // Retrying after spawn error also rejects cleanly with Frame3DError
    await assert.rejects(() => pool.inspect("anything2.glb"), Frame3DError);
  } finally {
    await pool.close();
  }
});

test("Frame3DPool timeout isolates old child exit from immediate retry", { skip: !fs.existsSync(BIN) }, async () => {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), "frame3d-node-timeout-"));
  const stl = path.join(dir, "tri.stl");
  fs.writeFileSync(
    stl,
    "solid tri\nfacet normal 0 0 1\n  outer loop\n    vertex 0 0 0\n    vertex 1 0 0\n    vertex 0 1 0\n  endloop\nendfacet\nendsolid tri\n"
  );
  const pool = new Frame3DPool({ binary: BIN, workers: 1, device: "auto" });
  try {
    // 1 ms timeout forces child kill; immediate retry must spawn a fresh worker and succeed.
    await assert.rejects(
      () => pool.render({ input: stl, output: path.join(dir, "t.png"), size: 256 }, { timeoutMs: 1 }),
      Frame3DError
    );
    const meta = await pool.inspect(stl, { timeoutMs: 15000 });
    assert.equal(meta.ok, true);
    assert.equal(meta.info.format, "stl");
  } finally {
    await pool.close();
    fs.rmSync(dir, { recursive: true, force: true });
  }
});
