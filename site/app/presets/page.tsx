import Link from "next/link";
import { PresetGrid } from "@/components/PresetGrid";
import { pageMeta } from "@/lib/seo";

export const metadata = pageMeta({
  path: "/presets/",
  title: "3D render presets, styles, and lighting",
  description: "Gallery of every Frame3D scene preset, surface style, lighting setup, camera view, motion, and environment, each with the command that renders it.",
});

export default function Presets() {
  return (
    <>
      <div className="wrap page-head">
        <h1>Presets</h1>
        <p className="lead">
          Every built-in scene preset, surface style, lighting setup, view, motion, and environment. Scenes configure the full stage
          at once; individual flags override any part. The full catalog is also available in{" "}
          <a className="inline" href="/presets.json">presets.json</a> and <code>frame3d presets --json</code>.
        </p>
      </div>
      <section className="wrap" style={{ paddingBottom: 96 }}>
        <PresetGrid />
        <p className="muted" style={{ marginTop: 56 }}>
          Presets are plain JSON files in <code>share/frame3d/presets/</code>.{" "}
          <Link className="inline" href="/docs/presets/">Customize or create your own</Link>
        </p>
      </section>
    </>
  );
}
