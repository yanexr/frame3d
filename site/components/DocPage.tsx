import Link from "next/link";
import { docs, docUrl, mdUrl, nav, readDoc } from "@/lib/content.ts";
import { render } from "@/lib/markdown";
import { site } from "@/site.config.ts";
import { CopyButton } from "./CopyButton";
import { breadcrumbSchema, pageMeta } from "@/lib/seo";
import { DocNav, Toc } from "./DocNav";
import { DocFooter } from "./Footer";
import { JsonLd } from "./JsonLd";

export async function DocPage({ slug }: { slug: string }) {
  const doc = readDoc(slug);
  const { html, toc } = await render(doc.body);
  const all = docs();
  const i = all.findIndex((d) => d.slug === slug);
  const prev = all[i - 1];
  const next = all[i + 1];
  const groups = nav.map((g) => ({ title: g.title, items: g.items.map((s) => ({ href: docUrl(s), title: readDoc(s).short })) }));
  const group = nav.find((g) => g.items.includes(slug))?.title;

  return (
    <div className="docs">
      {slug !== "index" && <JsonLd data={breadcrumbSchema([{ name: "Docs", path: "/docs/" }, { name: doc.title, path: docUrl(slug) }])} />}
      <DocNav groups={groups} />
      <article className="doc">
        <div className="doc-in">
          {group && <p className="doc-crumb">{group}</p>}
          <div className="doc-title">
            <h1>{doc.title}</h1>
            <CopyButton url={mdUrl(slug)} label="Copy page as Markdown" />
          </div>
          <p className="doc-desc">{doc.description}</p>
          <div className="prose" dangerouslySetInnerHTML={{ __html: html }} />
          <nav className="pager" aria-label="Pages">
            {prev && <Link href={docUrl(prev.slug)}><span>Previous</span>{prev.title}</Link>}
            {next && <Link className="next" href={docUrl(next.slug)}><span>Next</span>{next.title}</Link>}
          </nav>
          <DocFooter />
        </div>
      </article>
      <Toc items={toc} edit={`${site.github}/edit/main/site/content/docs/${slug}.md`} />
    </div>
  );
}

export function docMeta(slug: string) {
  const doc = readDoc(slug);
  return pageMeta({ path: docUrl(slug), title: doc.seo, description: doc.description, markdown: mdUrl(slug) });
}
