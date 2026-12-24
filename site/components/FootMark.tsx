import { logoPath } from "./Logo";

// The logo and the name as one drawing, cropped to the ink so it spans the content width exactly.
// Measured for Instrument Sans 600 at 200px with -0.06em tracking: caps 146 high, ink 12 to 795 from the origin.
export function FootMark() {
  return (
    <svg className="foot-mark" viewBox="0 0 940 148" aria-hidden>
      <path d={logoPath} fillRule="evenodd" transform="scale(0.30833) translate(-44 -16)" />
      <text x="144.7" y="146">Frame3D</text>
    </svg>
  );
}
