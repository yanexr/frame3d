import Link from "next/link";
import { DownloadList } from "@/components/DownloadList";
import { pageMeta } from "@/lib/seo";
import { site } from "@/site.config.ts";

export const metadata = pageMeta({
  path: "/download/",
  title: "Download for Windows, Linux, macOS, and Docker",
  description: `Download Frame3D ${site.version}: Windows installer with File Explorer 3D thumbnails, portable Linux and macOS binaries, minimal Docker images, and Python wheels. MIT licensed.`,
});

export default function DownloadPage() {
  return (
    <>
      <div className="wrap page-head">
        <h1>Download</h1>
        <p className="lead">
          Frame3D {site.version}, MIT licensed. Release archives, Python wheels, and checksums are published on{" "}
          <a className="inline" href={site.releases}>GitHub Releases</a> (
          <a className="inline" href={site.download("SHA256SUMS.txt")}>SHA256SUMS.txt</a>).
        </p>
      </div>
      <section className="wrap" style={{ paddingBottom: 24 }}>
        <DownloadList full />
      </section>
      <section className="section">
        <div className="wrap split" style={{ alignItems: "start" }}>
          <div className="head">
            <h2>Libraries and source</h2>
            <p className="muted">
              Embed the renderer in your own application or build it from source. Every desktop bundle includes the C99 header and
              shared library.
            </p>
          </div>
          <div className="get two">
            {[
              ["/docs/python/", "Python", "In-process ctypes binding; prebuilt wheels on GitHub Releases"],
              ["/docs/node/", "Node.js", "TypeScript worker pool built on frame3d batch"],
              ["/docs/c/", "C and C++", "Stable C99 ABI (frame3d_c.h) and C++20 core"],
              ["/docs/install/#build-from-source", "Build from source", "CMake, C++20, Filament, and Vulkan or Metal"],
            ].map(([href, name, text]) => (
              <Link key={href} href={href} className="get-row">
                <h3>{name}</h3>
                <p>{text}</p>
              </Link>
            ))}
          </div>
        </div>
      </section>
    </>
  );
}
