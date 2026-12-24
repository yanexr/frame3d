import { Marked, type Tokens } from "marked";
import { createHighlighter, type Highlighter } from "shiki";

const langs = ["sh", "powershell", "json", "python", "ts", "c", "cpp", "html", "text"] as const;
const copyIcon = `<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.6" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><rect x="8.5" y="8.5" width="11" height="11" rx="2"/><path d="M15.5 8.5V6a1.5 1.5 0 0 0-1.5-1.5H6A1.5 1.5 0 0 0 4.5 6v8A1.5 1.5 0 0 0 6 15.5h2.5"/></svg>`;

// Darker (or lighter) steps of the theme colours that are too faint on our code background. All reach at least 5.5:1.
const colorReplacements = {
  "vitesse-dark": {
    "#666666": "#9c9ca5", "#758575dd": "#93a393", "#4d9375": "#5fa888", "#cb7676": "#d98686",
    "#c98a7d77": "#c98a7d", "#b8a96577": "#b8a965",
  },
  "vitesse-light": {
    "#999999": "#5b5b62", "#a0ada0": "#5f6b5f", "#59873a": "#426a28", "#b56959": "#9a4634", "#b5695977": "#9a4634",
    "#998418": "#6f5e00", "#99841877": "#6f5e00", "#a65e2b": "#8a4a1c", "#b07d48": "#7f5524", "#2f798a": "#22606f",
    "#2e8f82": "#1c675d", "#ab5959": "#964545", "#1e754f": "#1a6644", "#296aa3": "#235c8e",
  },
};

let highlighter: Promise<Highlighter> | null = null;

const esc = (s: string) => s.replace(/&/g, "&amp;").replace(/</g, "&lt;").replace(/>/g, "&gt;").replace(/"/g, "&quot;");

export const slugify = (t: string) =>
  t.toLowerCase().replace(/<[^>]+>/g, "").replace(/[`*]/g, "").replace(/&[a-z]+;/g, "").replace(/[^a-z0-9]+/g, "-").replace(/^-|-$/g, "");

/** Highlighted code block with an optional file label and a copy icon. */
export async function codeBlock(code: string, lang = "text", label?: string) {
  highlighter ??= createHighlighter({ themes: ["vitesse-dark", "vitesse-light"], langs: [...langs] });
  const h = await highlighter;
  const l = (langs as readonly string[]).includes(lang) ? lang : lang === "bash" ? "sh" : "text";
  const html = h.codeToHtml(code.replace(/\n$/, ""), { lang: l, themes: { dark: "vitesse-dark", light: "vitesse-light" }, defaultColor: false, colorReplacements });
  const head = label ? `<div class="code-label">${esc(label)}</div>` : "";
  return `<div class="code">${head}<button type="button" class="copy icon-btn" aria-label="Copy code" title="Copy">${copyIcon}</button>${html}</div>`;
}

export type Heading = { id: string; text: string };

/** Markdown to HTML, plus the list of h2 headings for the table of contents. */
export async function render(md: string) {
  const toc: Heading[] = [];
  const marked = new Marked({
    async: true,
    gfm: true,
    async walkTokens(token) {
      if (token.type === "code") {
        const t = token as Tokens.Code & { html?: string };
        t.html = await codeBlock(t.text, (t.lang ?? "text").split(/\s/)[0]);
      }
    },
    renderer: {
      code(token) {
        return (token as Tokens.Code & { html?: string }).html ?? "";
      },
      // Inline code never breaks inside a word (so --size stays whole), but long snippets may wrap at spaces.
      codespan({ text }) {
        const raw = text.replace(/&lt;/g, "<").replace(/&gt;/g, ">").replace(/&quot;/g, '"').replace(/&#39;/g, "'").replace(/&amp;/g, "&");
        if (!raw.includes(" ")) return `<code>${esc(raw)}</code>`;
        return `<code class="ws">${raw.split(" ").map((w) => `<span>${esc(w)}</span>`).join(" ")}</code>`;
      },
      heading({ tokens, depth }) {
        const text = this.parser.parseInline(tokens);
        const id = slugify(text);
        if (depth === 2) toc.push({ id, text: text.replace(/<[^>]+>/g, "") });
        return `<h${depth} id="${id}"><a href="#${id}">${text}</a></h${depth}>\n`;
      },
      link({ href, tokens }) {
        const text = this.parser.parseInline(tokens);
        const external = /^https?:/.test(href);
        return `<a href="${esc(href)}"${external ? ' rel="noopener"' : ""}>${text}</a>`;
      },
    },
  });
  const html = (await marked.parse(md)).replace(/<table>/g, '<div class="table"><table>').replace(/<\/table>/g, "</table></div>");
  return { html, toc };
}
