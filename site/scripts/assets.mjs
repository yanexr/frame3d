// Writes the share card, icons and the WebP copy of the pass slider's colour image into public/.
// Run it by hand with `npm run assets` after changing the logo, the headline or the hero render. The results are committed.

import { readFileSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { createElement as h } from "react";
import { ImageResponse } from "next/og.js";
import sharp from "sharp";

const pub = join(process.cwd(), "public");
const mark = readFileSync(join(pub, "icon.svg"), "utf8").match(/ d="([^"]+)"/)[1];
const svg = (color, box = 512, pad = 0) =>
  `<svg xmlns="http://www.w3.org/2000/svg" viewBox="${-pad} ${-pad} ${box + 2 * pad} ${box + 2 * pad}"><path fill="${color}" fill-rule="evenodd" d="${mark}"/></svg>`;

// Without a browser user agent, Google Fonts answers with a TTF, which next/og can read.
const css = await (await fetch("https://fonts.googleapis.com/css2?family=Instrument+Sans:wght@600")).text();
const font = await (await fetch(css.match(/url\((https:[^)]+)\)/)[1])).arrayBuffer();

const shot = await sharp(join(pub, "renders/zenit/960/e15-a30.webp")).trim().png().toBuffer({ resolveWithObject: true });
const camera = { src: `data:image/png;base64,${shot.data.toString("base64")}`, height: 306, width: Math.round((306 * shot.info.width) / shot.info.height) };
const corner = (pos, borders) => h("div", { style: { position: "absolute", width: 24, height: 24, borderColor: "#ff5a36", borderStyle: "solid", borderWidth: 0, ...pos, ...borders } });

// Everything that matters sits in the middle 630 px, because small chat previews crop to a centred square.
// No text in the bottom 90 px, where X draws the page title over the image.
const m = 36;
const card = h("div", { style: { width: "100%", height: "100%", display: "flex", flexDirection: "column", alignItems: "center", paddingTop: 44, background: "#0a0a0b", color: "#f2f2f3", fontFamily: "Instrument Sans" } },
  h("div", { style: { display: "flex", alignItems: "center", gap: 12, fontSize: 28, letterSpacing: "-0.02em" } },
    h("img", { src: `data:image/svg+xml;base64,${Buffer.from(svg("#f2f2f3")).toString("base64")}`, width: 40, height: 40 }), "Frame3D"),
  h("div", { style: { display: "flex", flexDirection: "column", alignItems: "center", marginTop: 22, fontSize: 80, lineHeight: 1, letterSpacing: "-0.045em" } }, h("span", null, "Turn 3D files"), h("span", null, "into images.")),
  h("img", { ...camera, style: { marginTop: 24 } }),
  corner({ top: m, left: m }, { borderTopWidth: 2, borderLeftWidth: 2 }),
  corner({ top: m, right: m }, { borderTopWidth: 2, borderRightWidth: 2 }),
  corner({ bottom: m, left: m }, { borderBottomWidth: 2, borderLeftWidth: 2 }),
  corner({ bottom: m, right: m }, { borderBottomWidth: 2, borderRightWidth: 2 }));

// JPEG, because several apps do not show WebP previews.
const png = await new ImageResponse(card, { width: 1200, height: 630, fonts: [{ name: "Instrument Sans", data: font, weight: 600 }] }).arrayBuffer();
await sharp(Buffer.from(png)).jpeg({ quality: 90, chromaSubsampling: "4:4:4" }).toFile(join(pub, "og.jpg"));

await sharp(Buffer.from(svg("#f2f2f3", 512, 110))).resize(180, 180).flatten({ background: "#0a0a0b" }).png().toFile(join(pub, "apple-touch-icon.png"));

// favicon.ico: one 48 px PNG in an ICO container, for clients that cannot read icon.svg.
// An ICO cannot follow the theme, so it is the white logo on a black tile, which shows on light and dark tabs.
const icon = await sharp(Buffer.from(svg("#f2f2f3", 512, 60).replace("<path", '<rect x="-60" y="-60" width="632" height="632" rx="80" fill="#0a0a0b"/><path'))).resize(48, 48).png().toBuffer();
const head = Buffer.alloc(22);
head.writeUInt16LE(1, 2); head.writeUInt16LE(1, 4);
head[6] = 48; head[7] = 48;
head.writeUInt16LE(1, 10); head.writeUInt16LE(32, 12);
head.writeUInt32LE(icon.length, 14); head.writeUInt32LE(22, 18);
writeFileSync(join(pub, "favicon.ico"), Buffer.concat([head, icon]));

await sharp(join(pub, "renders/pack/rgb.png")).webp({ quality: 90 }).toFile(join(pub, "renders/pack/rgb.webp"));
console.log("wrote og.jpg, apple-touch-icon.png, favicon.ico, renders/pack/rgb.webp");
