// Presets shown on the site, in display order, matching the images rendered by scripts/render.mjs.

export const turntable = { azimuths: 36, elevations: [0, 15, 30, 45] };

export const scenes: [string, string][] = [
  ["catalog", "Transparent cutout with a longer perspective lens"],
  ["gallery", "Bright studio room with a soft satin floor reflection"],
  ["gallery-dark", "Dark studio with a glossy reflective floor"],
  ["limelight", "Warm floor light strip with a cool key light"],
  ["studio-sweep", "Seamless gray backdrop with a soft ground shadow"],
  ["museum", "Warm overhead key against a dark umber backdrop"],
  ["rim", "Amber and blue edge lights on dark gray"],
  ["product", "Soft showroom lighting on a satin floor"],
  ["editorial", "Warm key light against a dark brown backdrop"],
  ["pastel", "Soft lilac gradient with a gentle shadow"],
  ["dramatic", "Low-key side lighting on a black floor"],
  ["backlit", "Strong rim light from behind on a glossy floor"],
  ["split", "Cool and warm lighting from opposite sides"],
  ["neon", "Colored rim lights on a dark satin floor"],
  ["outdoor", "Overcast daylight on a matte ground plane"],
  ["sculpt", "Matte clay finish under dramatic lighting"],
  ["cad", "Isometric orthographic view on light gray"],
  ["blueprint", "White line drawing on blueprint blue"],
  ["drawing", "Isometric line drawing on white"],
  ["elevation", "Front orthographic line drawing on white"],
  ["maquette", "Warm white architectural study model"],
  ["surface", "Tight crop for tabletop and fabric material previews"],
  ["exploded", "Multi-part assembly with parts separated"],
];

export const styles: [string, string][] = [
  ["pbr", "Original model materials and textures"],
  ["clay", "Uniform matte surface without textures"],
  ["wireframe", "Triangle edges on a transparent background"],
  ["clay-wire", "Matte clay surface with overlaid wireframe"],
  ["normals", "World-space surface normals mapped to RGB"],
  ["toon", "Flat cel-shaded lighting"],
  ["matcap", "Sculpting-style lit sphere shading"],
  ["zebra", "Reflection stripes for checking surface curvature"],
  ["xray", "Translucent shading to inspect interior parts"],
  ["uv-checker", "Checkerboard grid for inspecting UV stretching and seams"],
  ["parts", "Distinct shaded color per mesh part"],
  ["part-id", "Flat exact color per mesh part for segmentation masks"],
  ["depth", "Linear camera-forward depth, white near and dark far"],
  ["depth-color", "False-color depth from yellow (near) to violet (far)"],
  ["silhouette", "Solid white foreground mask"],
  ["blueprint", "Visible outlines and creases on blue"],
  ["linework", "Dark outlines and creases on white faces"],
];

export const lighting: [string, string][] = [
  ["neutral", "Default untinted room light with no floor"],
  ["museum", "Warm overhead pool with cool edge fill"],
  ["limelight", "Warm amber highlight with a cool key light"],
  ["swatch", "High softbox with a cool rim light for materials"],
  ["raking", "Low side light to emphasize surface texture and relief"],
  ["paper", "Even light on a white background for line drawings"],
  ["rim", "Opposing amber and blue edge lights"],
  ["studio", "Balanced four-panel studio light"],
  ["showroom", "Broad, even overhead lighting"],
  ["gallery-dark", "Focused overhead spotlight in a dark room"],
  ["warm", "Warm tungsten key light"],
  ["pastel", "Soft, cool studio fill"],
  ["dramatic", "High-contrast side key with a cool rim"],
  ["backlit", "Strong backlight separating the silhouette"],
  ["split", "Cool and warm lights from opposite sides"],
  ["outdoor", "Soft overcast daylight"],
  ["neon", "Colored rim lights"],
  ["cad", "Flat, even technical lighting"],
  ["blueprint", "Flat lighting for line styles"],
  ["studio-sweep", "Broad front key with a soft rim"],
];

export const views: [string, string][] = [
  ["hero", "32° azimuth, 18° elevation, perspective"],
  ["three-quarter", "35° azimuth, 22° elevation"],
  ["front", "Straight on (0° azimuth, 0° elevation)"],
  ["right", "Right side (90° azimuth)"],
  ["back", "Rear view (180° azimuth)"],
  ["left", "Left side (-90° azimuth)"],
  ["top", "Top-down (90° elevation)"],
  ["bottom", "Bottom-up (-90° elevation)"],
  ["isometric", "Orthographic at 45° azimuth, 35.264° elevation"],
  ["rear-quarter", "145° azimuth, 18° elevation"],
  ["high-angle", "60° elevation with a narrow perspective lens"],
  ["low-angle", "Near ground level (3° elevation) with a wider lens"],
  ["portrait", "Low eye-level angle with a tight lens"],
];

export const motions: [string, string][] = [
  ["turntable", "One full 360° rotation"],
  ["orbit-grid", "Full rotations across multiple elevations with shared framing"],
  ["pendulum", "Level side-to-side swing"],
  ["crane", "Rises from ground level to a high angle"],
  ["push-in", "Moves smoothly closer along the viewing axis"],
  ["showcase", "Gentle side-to-side and vertical sweep"],
  ["explode", "Separates mesh parts, pauses, and reassembles"],
  ["reveal", "Rises while moving closer"],
];

export const environments: [string, string][] = [
  ["neutral", "Untinted studio room (default)"],
  ["softbox", "Wide white light banks for reflective surfaces"],
  ["low-key", "Narrow light strips with deep shadows"],
  ["color-gels", "Teal and indigo strip lights"],
  ["studio", "Balanced studio light panels"],
  ["photo-studio", "Photographic studio with softboxes"],
  ["overcast", "Outdoor overcast sky"],
  ["swatch", "High white bank with a cool rim strip"],
  ["warm-loft", "Warm indoor room with daylight windows"],
];

export const catalogModels = [
  { key: "zenit", name: "Camera", file: "zenit_6_camera.glb" },
  { key: "lounge", name: "Lounge chair", file: "mid_century_lounge_chair_4k.gltf" },
  { key: "bust", name: "Bust", file: "sculpture_bust_of_roza_loewenfeld.glb" },
] as const;

export const materialShapes = ["sphere", "table", "drape", "folds"] as const;
// The wide tabletop camera measures the same patch for a smooth plane and
// displaced stone. Fitting each bounding box independently shifts the crop.
const tableCamera = {
  position: [-0.66656, 1.34178, 1.06379],
  target: [-0.0286, 0, 0.0939],
  fov: 20.42,
};
export const swatches = [
  { key: "dark_rock", label: "Dark rock", pair: ["sphere", "table"], relief: [0.16, 0.082], exposure: [1.35, 1.26] },
  { key: "oak_wood_planks", label: "Oak planks", pair: ["sphere", "table"], exposure: [0.19, -0.4] },
  { key: "fabric_pattern_07", label: "Gingham", pair: ["drape", "folds"], exposure: [0.13, 0.1] },
  { key: "velour_velvet", label: "Velvet", pair: ["drape", "folds"], exposure: [0.15, 0.19] },
].flatMap(({ key, label, pair, exposure, relief }) => pair.map((shape, i) => ({
  id: key + "-" + shape,
  label, file: key + "_4k.gltf",
  options: {
    material: shape,
    size: i ? "1520x760" : shape === "drape" ? "717x760" : relief ? "764x760" : "760x760",
    ...(exposure?.[i] ? { exposure: exposure[i] } : {}),
    ...(relief ? { height_map: "dark_rock_disp_1k.jpg", displacement: relief[i] } : {}),
    ...(shape === "table" ? { tiles: 2, camera: tableCamera } : {}),
    ...(shape === "table" && !relief ? { lighting: "neutral" } : {}),
    ...(shape === "sphere" ? relief ? { tiles: 1.16 } : { tiles: 1.15, env_rotation: 32 } : {}),
    ...(shape === "drape" ? { azimuth: -6, elevation: 3 } : {}),
    ...(shape === "folds" ? { tiles: 1.04 } : {}),
    ...(i ? { preset: "surface" } : {}),
  },
})));
