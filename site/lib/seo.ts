import type { Metadata } from "next";
import { site } from "@/site.config.ts";

type Page = { path: string; title: string; description: string; markdown?: string };

/** Title, description, canonical URL and share card for one page. The home page passes its full title. */
export function pageMeta({ path, title, description, markdown }: Page): Metadata {
  const full = path === "/" ? title : `${title} · ${site.name}`;
  return {
    title: { absolute: full },
    description,
    alternates: { canonical: path, types: markdown ? { "text/markdown": markdown } : undefined },
    openGraph: {
      type: "website",
      siteName: site.name,
      url: path,
      title: full,
      description,
      images: [{ url: "/og.jpg", width: 1200, height: 630, alt: "Frame3D: fast headless 3D renderer and file thumbnailer" }],
    },
    twitter: { card: "summary_large_image" },
  };
}

/** The software itself, for search engines. No ratings: there are none to report. */
export const softwareSchema = {
  "@context": "https://schema.org",
  "@graph": [
    { "@type": "WebSite", "@id": `${site.url}/#site`, name: site.name, url: `${site.url}/` },
    {
      "@type": "SoftwareApplication",
      "@id": `${site.url}/#software`,
      name: site.name,
      description: site.description,
      url: `${site.url}/`,
      image: `${site.url}/og.jpg`,
      applicationCategory: "DeveloperApplication",
      operatingSystem: "Windows, Linux, macOS",
      softwareVersion: site.version,
      downloadUrl: `${site.url}/download/`,
      softwareHelp: `${site.url}/docs/`,
      license: "https://opensource.org/license/mit",
      sameAs: site.github,
      offers: { "@type": "Offer", price: 0, priceCurrency: "USD" },
    },
  ],
};

export const breadcrumbSchema = (items: { name: string; path: string }[]) => ({
  "@context": "https://schema.org",
  "@type": "BreadcrumbList",
  itemListElement: items.map((x, i) => ({ "@type": "ListItem", position: i + 1, name: x.name, item: `${site.url}${x.path}` })),
});
