import { Bars } from "@/components/Bars";
import { BenchModels } from "@/components/BenchModels";
import { benchModels, cpuWarm, gpuCold, gpuWarm, imageSizesFull, modelInfo } from "@/lib/bench";
import { codeBlock } from "@/lib/markdown";
import { pageMeta } from "@/lib/seo";
import { site } from "@/site.config.ts";

export const metadata = pageMeta({
  path: "/benchmarks/",
  title: "Benchmarks: Frame3D vs Three.js, F3D, and Blender",
  description: "GPU and CPU render times, cold starts, and Docker image sizes comparing Frame3D with headless Three.js, F3D, and Blender EEVEE on the same models and hardware.",
});

const reproduce = `git clone ${site.github}
cd ${site.repo}

# GPU: Frame3D, F3D, Three.js + Chrome, Blender
python bench/compare/run_benchmark.py --prepare
python bench/compare/run_benchmark.py --run

# CPU only, in Docker
docker build -f bench/compare/docker/Dockerfile.f3d -t bench-f3d-cpu bench/compare
docker build -f bench/compare/docker/Dockerfile.threejs -t bench-threejs-cpu bench/compare
python bench/compare/run_cpu_docker_benchmark.py`;

export default async function Benchmarks() {
  const code = await codeBlock(reproduce, "sh");
  return (
    <>
      <div className="wrap page-head">
        <h1>Benchmarks</h1>
        <p className="lead">
          Four public models rendered to 512 × 512 transparent PNGs with image-based lighting, a key light, anti-aliasing, and tone
          mapping on the same machine. Lower values are faster or smaller.
        </p>
      </div>

      <section className="wrap" style={{ paddingBottom: 24 }}>
        <BenchModels models={benchModels} info={modelInfo} gpu={gpuWarm} cpu={cpuWarm} />
      </section>

      <section className="section">
        <div className="wrap bench-page">
          <div>
            <h3>Cold start</h3>
            <p className="sub">DamagedHelmet.glb, single CLI run from launch to written file (median of 5 runs)</p>
            <Bars rows={gpuCold} />
          </div>
          <div>
            <h3>CPU Docker image size</h3>
            <p className="sub">Uncompressed image size, with compressed download size</p>
            <Bars rows={imageSizesFull} />
          </div>
        </div>
        <div className="wrap">
          <p className="muted" style={{ marginTop: 40, maxWidth: "46em" }}>
            <code>cpu-swiftshader</code> trades render speed (448–1,670 ms per frame across these models) for a much smaller
            container (30.8 MB uncompressed, 9.3 MB compressed). Use <code>cpu</code> (llvmpipe) for higher throughput and full
            material support.
          </p>
        </div>
      </section>

      <section className="section" style={{ paddingTop: 0 }}>
        <div className="wrap split" style={{ alignItems: "start" }}>
          <div style={{ display: "grid", gap: 16 }}>
            <h2>Methodology</h2>
            <p className="muted">
              GPU timings ran on Windows; CPU timings ran in Linux containers on the same machine with <code>--cpus=4</code>. Warm
              runs reuse a single process: <code>frame3d batch</code>, an F3D session, a reused Chrome page writing PNGs via{" "}
              <code>canvas.toDataURL()</code> (without shadows or SSAO), and a Blender Python loop. Frame3D ran{" "}
              <code>--preset product</code> with PCSS soft shadows, a shadow catcher, GTAO ambient occlusion, and 4× MSAA.
            </p>
          </div>
          <dl className="specs">
            <dt>CPU</dt><dd>AMD Ryzen 5 3600 (6 cores, 16 GB RAM)</dd>
            <dt>GPU</dt><dd>AMD Radeon RX 580 (Vulkan 1.3)</dd>
            <dt>Frame3D</dt><dd>2.0.0 (Filament 1.81.1)</dd>
            <dt>Three.js</dt><dd>0.187.0 in Chrome 158 (Playwright); Chromium + SwiftShader in Docker</dd>
            <dt>F3D</dt><dd>4.0.1</dd>
            <dt>Blender</dt><dd>5.3.0 (EEVEE)</dd>
            <dt>CPU driver</dt><dd>Mesa llvmpipe 25.0.7</dd>
            <dt>Warm runs</dt><dd>24 frames (GPU), 12 frames (CPU)</dd>
            <dt>Cold runs</dt><dd>Median of 5 runs</dd>
          </dl>
        </div>
      </section>

      <section className="section" style={{ paddingTop: 0 }}>
        <div className="wrap split" style={{ alignItems: "start" }}>
          <div style={{ display: "grid", gap: 16 }}>
            <h2>Reproduce</h2>
            <p className="muted">
              The benchmark scripts download the test models, run each renderer, and save the comparison images shown above.
            </p>
            <p><a className="more" href={`${site.github}/tree/main/bench/compare`}>bench/compare on GitHub</a></p>
          </div>
          <div dangerouslySetInnerHTML={{ __html: code }} />
        </div>
      </section>
    </>
  );
}
