// The one place to change owner, repository, domain, or version.
const owner = "yanexr";
const repo = "frame3d";

export const site = {
  name: "Frame3D",
  version: "2.0.0",
  url: "https://frame3d.dev",
  description:
    "Fast, self-contained headless 3D renderer for GLB, glTF, OBJ, FBX, STL, PLY, 3MF, and USD. Desktop thumbnails, CLI, batch jobs, HTTP server, Docker, and SDKs.",
  github: `https://github.com/${owner}/${repo}`,
  releases: `https://github.com/${owner}/${repo}/releases/latest`,
  download: (asset: string) => `https://github.com/${owner}/${repo}/releases/latest/download/${asset}`,
  image: `ghcr.io/${owner}/${repo}`,
  owner,
  repo,
};
