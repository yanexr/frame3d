import type { MetadataRoute } from "next";
import { docUrl, nav } from "@/lib/content.ts";
import { site } from "@/site.config.ts";

export const dynamic = "force-static";

export default function sitemap(): MetadataRoute.Sitemap {
  const pages = ["/", "/download/", "/presets/", "/benchmarks/", ...nav.flatMap((g) => g.items).map(docUrl)];
  return pages.map((p) => ({ url: `${site.url}${p}` }));
}
