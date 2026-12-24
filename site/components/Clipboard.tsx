"use client";

import { useEffect } from "react";

const check = `<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.6" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><path d="m5 12.5 4.5 4.5L19 7.5"/></svg>`;

// One listener for the copy icons inside rendered Markdown and other static HTML.
// A button copies data-copy, or the text of the code block it sits in.
export function Clipboard() {
  useEffect(() => {
    const onClick = async (e: MouseEvent) => {
      const btn = (e.target as HTMLElement).closest<HTMLButtonElement>("button.copy, button[data-copy]");
      if (!btn) return;
      const text = btn.dataset.copy ?? btn.closest(".code, .cmd")?.querySelector("pre, code")?.textContent ?? "";
      try {
        await navigator.clipboard.writeText(text);
        const before = btn.innerHTML;
        btn.dataset.done = "";
        if (btn.querySelector("svg")) btn.innerHTML = check;
        else btn.textContent = "Copied";
        setTimeout(() => { btn.innerHTML = before; delete btn.dataset.done; }, 1400);
      } catch {}
    };
    document.addEventListener("click", onClick);
    return () => document.removeEventListener("click", onClick);
  }, []);
  return null;
}
