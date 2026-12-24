import Link from "next/link";
import { turntable } from "@/lib/catalog";
import { Turntable } from "@/components/Turntable";
import { Explorer } from "@/components/Explorer";
import { Looks } from "@/components/Looks";
import { Materials } from "@/components/Materials";
import { Wipe } from "@/components/Wipe";
import { BenchPick } from "@/components/BenchPick";
import { CodeTabs } from "@/components/CodeTabs";
import { DownloadList } from "@/components/DownloadList";
import { codeBlock } from "@/lib/markdown";
import models from "@/lib/models.json";
import { JsonLd } from "@/components/JsonLd";
import { pageMeta, softwareSchema } from "@/lib/seo";
import { site } from "@/site.config.ts";

export const metadata = pageMeta({ path: "/", title: "Frame3D: fast headless 3D renderer and file thumbnailer", description: site.description });

const I = site.image;

const examples: { label: string; lang: string; code: string; note?: string }[] = [
  {
    label: "CLI",
    lang: "sh",
    code: `frame3d render chair.glb -o chair.webp
frame3d render chair.glb --preset product --size 1024 --transparent -o chair.webp
frame3d render chair.glb --motion turntable --frames 24 --fps 24 -o spin.webp
frame3d inspect chair.glb --json
frame3d convert chair.fbx -o chair.glb`,
    note: 'See the <a href="/docs/cli-reference/">CLI reference</a> for all flags.',
  },
  {
    label: "Batch",
    lang: "sh",
    code: `cat > jobs.jsonl <<'EOF'
{"id":1,"input":"chair.glb","output":"front.webp","preset":"gallery","azimuth":0}
{"id":2,"input":"chair.glb","output":"side.webp","preset":"gallery","azimuth":90}
{"id":"meta","op":"inspect","input":"chair.glb","fast":true}
EOF

frame3d batch < jobs.jsonl`,
    note: 'Keeps the renderer and current model loaded between jobs. <a href="/docs/batch/">Batch processing</a>.',
  },
  {
    label: "HTTP",
    lang: "sh",
    code: `frame3d serve --port 8080

curl --data-binary @chair.glb \\
  "http://localhost:8080/render?preset=gallery&size=512&format=webp" -o chair.webp`,
    note: 'Built-in HTTP/1.1 API, also packaged as Docker server images. <a href="/docs/http/">HTTP server</a>.',
  },
  {
    label: "Docker",
    lang: "sh",
    code: `docker run --rm -v "$PWD:/work" -w /work ${I}:cpu \\
  render chair.glb --preset gallery -o chair.webp

# Stream jobs into a single container
docker run --rm -i -v "$PWD:/work" -w /work ${I}:cpu batch < jobs.jsonl`,
    note: 'CPU, GPU, and HTTP server images. <a href="/docs/docker/">Docker</a>.',
  },
  {
    label: "Python",
    lang: "python",
    code: `import frame3d

with frame3d.Renderer() as renderer, frame3d.Asset.load("chair.glb") as chair:
    renderer.render_file(chair, "chair.webp", size=512, preset="gallery")
    image = renderer.render_rgba(chair, size=256, style="clay")
    pixels = image.to_numpy()   # shape (256, 256, 4)`,
    note: 'In-process ctypes binding to libframe3d. <a href="/docs/python/">Python</a>.',
  },
  {
    label: "Node.js",
    lang: "ts",
    code: `import { Frame3DPool } from "frame3d";

const pool = new Frame3DPool({ workers: 2 });
const result = await pool.render({
  input: "chair.glb",
  output: "chair.webp",
  preset: "gallery",
});
await pool.close();`,
    note: 'Worker pool over batch mode with TypeScript types. <a href="/docs/node/">Node.js</a>.',
  },
  {
    label: "C",
    lang: "c",
    code: `frame3d_asset_t* asset = NULL;
frame3d_asset_load_file("chair.glb", &asset);
frame3d_renderer_t* renderer = NULL;
frame3d_renderer_create(NULL, &renderer);

frame3d_render_options_t opts = frame3d_render_options_default();
opts.width = opts.height = 512; opts.preset = "gallery";

frame3d_buffer_t webp = {0};
frame3d_renderer_render_encoded(renderer, asset, &opts, FRAME3D_FORMAT_WEBP, 85.0f, &webp);`,
    note: 'C99 ABI plus the C++20 core library. <a href="/docs/c/">C and C++</a>.',
  },
];

export default async function Home() {
  const tabs = await Promise.all(examples.map(async (e) => ({ label: e.label, html: await codeBlock(e.code, e.lang), note: e.note })));
  const zenit = models.zenit;

  return (
    <>
      <JsonLd data={softwareSchema} />
      <section className="hero">
        <div className="wrap hero-in">
          <div className="hero-copy">
            <h1>Turn 3D files into images.</h1>
            <p className="lead">
              Fast, self-contained rendering for GLB, glTF, OBJ, FBX, STL, PLY, 3MF, and USD, with no 3D editor or browser.
              Built for desktop thumbnails, CLI batch jobs, HTTP servers, and libraries, on GPU or CPU.
            </p>
            <div className="row">
              <Link className="btn primary" href="/download/">Download</Link>
              <Link className="btn" href="/docs/">Documentation</Link>
            </div>
          </div>
          <div>
            <Turntable
              base="/renders/zenit"
              label={`${zenit.name}, ${zenit.triangles.toLocaleString("en-US")} triangles`}
              {...turntable}
              start={[Math.round(turntable.azimuths / 12) % turntable.azimuths, Math.min(1, turntable.elevations.length - 1)]}
            />
          </div>
        </div>
      </section>

      <section className="section rise">
        <div className="wrap">
          <div className="head">
            <h2>Thumbnails in your file manager</h2>
            <p className="lead">
              On Windows, Frame3D adds transparent 3D previews and five sortable File Explorer columns: triangles, vertices,
              dimensions, textures, and animations. On Linux, it registers thumbnails for GNOME Files, Dolphin, Nemo, and Thunar.
            </p>
            <Link className="more" href="/docs/desktop/">Desktop thumbnails</Link>
          </div>
          <Explorer />
        </div>
      </section>

      <section className="section rise">
        <div className="wrap">
          <Looks>
            <h2>Presets and surface styles</h2>
            <p className="lead">
              Scene presets set lighting, floor, backdrop, and camera in one flag. Surface styles show clay shading, wireframes,
              normals, UVs, or part masks without changing the model.
            </p>
          </Looks>
        </div>
      </section>

      <section className="section rise">
        <div className="wrap">
          <div className="head">
            <h2>Material previews</h2>
            <p className="lead">
              Pass a glTF material or a folder of PBR texture maps to render consistent swatches on a sphere, a tabletop with height
              displacement, or draped cloth.
            </p>
          </div>
          <Materials />
        </div>
      </section>

      <section className="section rise">
        <div className="wrap split">
          <div className="head">
            <h2>Depth, normals, and masks</h2>
            <p className="lead">
              With <code>--data-pack</code>, Frame3D writes pixel-aligned depth maps (PNG, PFM, or OpenEXR), surface normals, and
              per-part ID masks alongside the RGB render and camera parameters in{" "}
              <a className="inline" href="/renders/pack/camera.json">camera.json</a>.
            </p>
            <Link className="more" href="/docs/output/">Sheets, animation, and passes</Link>
          </div>
          <Wipe />
        </div>
      </section>

      <section className="section rise">
        <div className="wrap">
          <div className="head">
            <h2>CLI, server, and libraries</h2>
            <p className="lead">
              One native binary backs the command line, persistent JSONL batch worker, built&#8209;in HTTP server, minimal Docker images,
              and C, Python, and Node.js bindings.
            </p>
          </div>
          <CodeTabs tabs={tabs} />
        </div>
      </section>

      <section className="section rise">
        <div className="wrap">
          <div className="head">
            <h2>Performance</h2>
            <p className="lead">
              Renders in milliseconds on GPU and runs headless on CPU in containers as small as 31 MB. Measured at 512 × 512 PNG across
              four public models alongside Three.js, F3D, and Blender.
            </p>
          </div>
          <BenchPick />
        </div>
      </section>

      <section className="section rise">
        <div className="wrap">
          <div className="head">
            <h2>Download</h2>
            <p className="lead">Version {site.version}, MIT licensed.</p>
          </div>
          <DownloadList />
          <p style={{ marginTop: 28 }}><Link className="more" href="/download/">All downloads and checksums</Link></p>
        </div>
      </section>
    </>
  );
}
