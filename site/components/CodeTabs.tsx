"use client";

import { useState } from "react";

export function CodeTabs({ tabs }: { tabs: { label: string; html: string; note?: string }[] }) {
  const [i, setI] = useState(0);
  return (
    <div className="code-tabs">
      <div role="tablist" aria-label="Examples" aria-orientation="vertical">
        {tabs.map((t, j) => (
          <button
            key={t.label}
            role="tab"
            id={`tab-${j}`}
            aria-selected={i === j}
            aria-controls="code-panel"
            onClick={() => setI(j)}
            onKeyDown={(e) => {
              const d = e.key === "ArrowDown" || e.key === "ArrowRight" ? 1 : e.key === "ArrowUp" || e.key === "ArrowLeft" ? -1 : 0;
              if (!d) return;
              e.preventDefault();
              const n = (i + d + tabs.length) % tabs.length;
              setI(n);
              document.getElementById(`tab-${n}`)?.focus();
            }}
            tabIndex={i === j ? 0 : -1}
          >
            {t.label}
          </button>
        ))}
      </div>
      <div id="code-panel" role="tabpanel" aria-labelledby={`tab-${i}`}>
        <div dangerouslySetInnerHTML={{ __html: tabs[i].html }} />
        {tabs[i].note && <p className="code-note" dangerouslySetInnerHTML={{ __html: tabs[i].note! }} />}
      </div>
    </div>
  );
}
