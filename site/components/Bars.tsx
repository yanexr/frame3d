export type BarRow = { label: string; value: number; text: string; us?: boolean };

/** Horizontal bars scaled to the largest value. Frame3D rows use the accent colour. */
export function Bars({ rows, max }: { rows: BarRow[]; max?: number }) {
  const top = max ?? Math.max(...rows.map((r) => r.value));
  return (
    <div className="bars">
      {rows.map((r) => (
        <div className="bar" key={r.label} data-us={r.us || undefined}>
          <span>{r.label}</span>
          <div className="bar-track">
            <div className="bar-fill" style={{ "--w": `${Math.max(0.6, (r.value / top) * 100)}%` } as React.CSSProperties} />
          </div>
          <span className="bar-v">{r.text}</span>
        </div>
      ))}
    </div>
  );
}
