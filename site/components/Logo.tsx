import type { SVGProps } from "react";

// The faceted hexagon from the first Frame3D, redrawn to be symmetric around the vertical axis.
// Every gap between facets is about 30 units wide.
export const logoPath =
  "M256 16 468 128V384L256 496 44 384V128Z" +
  "M256 142 350 306H162Z" +
  "M168 336H344L256 460Z" +
  "M80 150 230 131 139 287Z" +
  "M432 150 282 131 373 287Z" +
  "M131 113 240 56 241 99Z" +
  "M381 113 272 56 271 99Z" +
  "M73 211 117 316 73 348Z" +
  "M439 211 395 316 439 348Z" +
  "M87 375 133 342 204 436Z" +
  "M425 375 379 342 308 436Z";

// The ten facets, the triangular holes in the mark, as [x, y] corners.
export const facets: [number, number][][] = [
  [[256, 142], [350, 306], [162, 306]],
  [[168, 336], [344, 336], [256, 460]],
  [[80, 150], [230, 131], [139, 287]],
  [[432, 150], [282, 131], [373, 287]],
  [[131, 113], [240, 56], [241, 99]],
  [[381, 113], [272, 56], [271, 99]],
  [[73, 211], [117, 316], [73, 348]],
  [[439, 211], [395, 316], [439, 348]],
  [[87, 375], [133, 342], [204, 436]],
  [[425, 375], [379, 342], [308, 436]],
];

export function Mark(props: SVGProps<SVGSVGElement>) {
  return (
    <svg viewBox="0 0 512 512" aria-hidden {...props}>
      <path d={logoPath} fill="currentColor" fillRule="evenodd" />
    </svg>
  );
}
