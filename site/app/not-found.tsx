import Link from "next/link";

export default function NotFound() {
  return (
    <div className="wrap missing">
      <div className="vf" style={{ width: 120, height: 120, display: "grid", placeItems: "center", fontFamily: "var(--mono)", color: "var(--ink-3)" }}>404</div>
      <h1 style={{ fontSize: 36 }}>Page not found</h1>
      <p className="muted">The page you requested does not exist.</p>
      <div className="row" style={{ justifyContent: "center" }}>
        <Link className="btn primary" href="/">Home</Link>
        <Link className="btn" href="/docs/">Documentation</Link>
      </div>
    </div>
  );
}
