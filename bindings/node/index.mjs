import { spawn } from "node:child_process";
import readline from "node:readline";

export class Frame3DError extends Error {
  constructor(message) {
    super(message);
    this.name = "Frame3DError";
  }
}

class BatchWorker {
  constructor({ binary, device, maxTextureSize, env }) {
    this.binary = binary;
    this.device = device;
    this.maxTextureSize = maxTextureSize;
    this.env = env;
    this.state = null;
    this.nextId = 1;
    this.closed = false;
  }

  _failState(state, err) {
    if (this.state === state) this.state = null;
    try {
      state.rl.close();
    } catch {
      // Ignore close errors on torn-down stream.
    }
    for (const [, entry] of state.pending) {
      if (entry.timer) clearTimeout(entry.timer);
      entry.reject(err);
    }
    state.pending.clear();
  }

  _ensureStarted() {
    if (this.closed) throw new Frame3DError("Frame3D worker is closed");
    if (this.state && this.state.proc.exitCode === null && !this.state.proc.killed && !this.state.failed) {
      return this.state;
    }

    const args = ["batch", "--device", this.device];
    if (this.maxTextureSize > 0) args.push("--max-texture-size", String(this.maxTextureSize));
    const proc = spawn(this.binary, args, {
      stdio: ["pipe", "pipe", "pipe"],
      env: this.env ? { ...process.env, ...this.env } : process.env,
    });
    const rl = readline.createInterface({ input: proc.stdout, crlfDelay: Infinity });
    const state = {
      proc,
      rl,
      pending: new Map(),
      stderrTail: "",
      failed: false,
    };
    this.state = state;

    proc.stderr.on("data", (chunk) => {
      state.stderrTail = (state.stderrTail + chunk.toString("utf8")).slice(-2048);
    });
    proc.stdin.on("error", (err) => {
      state.failed = true;
      this._failState(state, new Frame3DError(`frame3d batch stdin error: ${err.message}`));
    });
    proc.on("error", (err) => {
      state.failed = true;
      this._failState(
        state,
        new Frame3DError(`failed to start frame3d binary '${this.binary}': ${err.message}`)
      );
    });
    rl.on("line", (line) => {
      if (!line.trim()) return;
      let msg;
      try {
        msg = JSON.parse(line);
      } catch {
        return;
      }
      const entry = state.pending.get(msg.id);
      if (!entry) return;
      state.pending.delete(msg.id);
      if (entry.timer) clearTimeout(entry.timer);
      if (msg.ok) entry.resolve(msg);
      else entry.reject(new Frame3DError(msg.error || "frame3d job failed"));
    });
    proc.on("exit", (code, signal) => {
      state.failed = true;
      const err = new Frame3DError(
        `frame3d batch worker exited (code=${code}, signal=${signal})${state.stderrTail ? `: ${state.stderrTail.trim()}` : ""}`
      );
      this._failState(state, err);
    });
    return state;
  }

  get inflight() {
    return this.state ? this.state.pending.size : 0;
  }

  send(payload, timeoutMs) {
    let state;
    try {
      state = this._ensureStarted();
    } catch (err) {
      return Promise.reject(err instanceof Frame3DError ? err : new Frame3DError(err.message));
    }
    const id = this.nextId++;
    return new Promise((resolve, reject) => {
      const timer = timeoutMs > 0
        ? setTimeout(() => {
            if (!state.pending.delete(id)) return;
            state.failed = true;
            if (this.state === state) this.state = null;
            try {
              state.proc.kill("SIGKILL");
            } catch {
              // Process may already have exited.
            }
            reject(new Frame3DError(`frame3d job timed out after ${timeoutMs} ms`));
          }, timeoutMs)
        : null;
      state.pending.set(id, { resolve, reject, timer });
      try {
        state.proc.stdin.write(JSON.stringify({ ...payload, id }) + "\n", (err) => {
          if (!err) return;
          const entry = state.pending.get(id);
          if (!entry) return;
          state.pending.delete(id);
          if (entry.timer) clearTimeout(entry.timer);
          entry.reject(new Frame3DError(`frame3d batch write failed: ${err.message}`));
        });
      } catch (err) {
        if (state.pending.delete(id)) {
          if (timer) clearTimeout(timer);
          reject(new Frame3DError(err.message));
        }
      }
    });
  }

  async close() {
    this.closed = true;
    const state = this.state;
    this.state = null;
    if (!state) return;
    const { proc } = state;
    if (proc.exitCode !== null || state.failed) {
      this._failState(state, new Frame3DError("Frame3D worker closed"));
      return;
    }
    await new Promise((resolve) => {
      const done = () => {
        clearTimeout(killTimer);
        resolve();
      };
      const killTimer = setTimeout(() => {
        try {
          proc.kill("SIGKILL");
        } catch {
          // Ignore kill errors.
        }
        resolve();
      }, 2000);
      proc.once("exit", done);
      proc.once("error", done);
      try {
        proc.stdin.end();
      } catch {
        try {
          proc.kill("SIGTERM");
        } catch {
          done();
        }
      }
    });
  }
}

export class Frame3DPool {
  constructor(options = {}) {
    const {
      binary = process.env.FRAME3D_BIN || "frame3d",
      workers = 1,
      device = "auto",
      maxTextureSize = 0,
      timeoutMs = 30000,
      env = null,
    } = options;
    if (!Number.isInteger(workers) || workers < 1) {
      throw new Frame3DError("workers must be a positive integer");
    }
    this.timeoutMs = timeoutMs;
    this.workers = Array.from({ length: workers }, () =>
      new BatchWorker({ binary, device, maxTextureSize, env })
    );
    this._rr = 0;
  }

  _pickWorker() {
    let best = this.workers[this._rr % this.workers.length];
    for (let i = 0; i < this.workers.length; i++) {
      const w = this.workers[(this._rr + i) % this.workers.length];
      if (w.inflight < best.inflight) best = w;
    }
    this._rr = (this._rr + 1) % this.workers.length;
    return best;
  }

  inspect(input, options = {}) {
    const timeoutMs = options.timeoutMs ?? this.timeoutMs;
    const payload = { op: "inspect", input };
    if (options.fast) payload.fast = true;
    return this._pickWorker().send(payload, timeoutMs);
  }

  convert(request, options = {}) {
    const timeoutMs = options.timeoutMs ?? this.timeoutMs;
    return this._pickWorker().send({ op: "convert", ...request }, timeoutMs);
  }

  render(request, options = {}) {
    const timeoutMs = options.timeoutMs ?? this.timeoutMs;
    return this._pickWorker().send({ op: "render", ...request }, timeoutMs);
  }

  async close() {
    await Promise.all(this.workers.map((w) => w.close()));
  }
}
