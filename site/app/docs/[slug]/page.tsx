import { DocPage, docMeta } from "@/components/DocPage";
import { nav } from "@/lib/content.ts";

export const dynamicParams = false;

export function generateStaticParams() {
  return nav.flatMap((g) => g.items).filter((s) => s !== "index").map((slug) => ({ slug }));
}

export async function generateMetadata({ params }: { params: Promise<{ slug: string }> }) {
  return docMeta((await params).slug);
}

export default async function Page({ params }: { params: Promise<{ slug: string }> }) {
  return <DocPage slug={(await params).slug} />;
}
