"use client";

import { useState } from "react";
import { Check, Copy } from "./icons";

/** A small icon button that copies text, or the text behind a URL. */
export function CopyButton({ text, url, label = "Copy" }: { text?: string; url?: string; label?: string }) {
  const [done, setDone] = useState(false);
  const copy = async () => {
    try {
      await navigator.clipboard.writeText(url ? await fetch(url).then((r) => r.text()) : text ?? "");
      setDone(true);
      setTimeout(() => setDone(false), 1400);
    } catch {}
  };
  return (
    <button type="button" className="icon-btn" onClick={copy} aria-label={done ? "Copied" : label} title={label} data-done={done || undefined}>
      {done ? <Check /> : <Copy />}
    </button>
  );
}
