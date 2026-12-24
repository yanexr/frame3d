export class Frame3DError extends Error {}

export interface Frame3DPoolOptions {
  binary?: string;
  workers?: number;
  device?: "auto" | "gpu" | "cpu";
  maxTextureSize?: number;
  timeoutMs?: number;
  env?: Record<string, string>;
}

export interface RenderRequest {
  input: string;
  output?: string;
  output_dir?: string;
  size?: number | string | [number, number];
  format?: "png" | "webp" | "jpg" | "jpeg" | "gif" | "rgba" | "mp4" | "webm";
  depth_format?: "pfm" | "exr" | "both";
  webp_quality?: number;
  jpeg_quality?: number;
  fps?: number;
  material?: "sphere" | "table" | "drape" | "folds";
  material_index?: number;
  tiles?: number;
  height_map?: string;
  displacement?: number;
  preset?: string;
  lighting?: string;
  environment?: string;
  env_rotation?: number;
  env_intensity?: number;
  background?: string | [number, number, number] | [number, number, number, number];
  style?: string;
  floor?: string;
  floor_reflection?: number;
  shadow_opacity?: number;
  shadow_softness?: number;
  floor_texture?: string;
  backdrop?: string;
  backdrop_colors?: string | [string, string] | [[number, number, number], [number, number, number]];
  projection?: "ortho" | "perspective";
  tone_mapper?: "aces" | "agx" | "pbr-neutral" | "linear";
  exposure?: number;
  msaa?: 1 | 2 | 4;
  ssao?: boolean;
  bloom?: boolean;
  vignette?: boolean;
  dof?: boolean;
  views?: string[];
  view?: string;
  contact_sheet?: boolean;
  inspect_sheet?: boolean;
  ortho_sheet?: boolean;
  data_pack?: boolean;
  motion?: string;
  frames?: number;
  elevations?: number[];
  clip?: string;
  clip_index?: number;
  scene?: number;
  variant?: string | number;
  variant_index?: number;
  nodes?: Array<string | number>;
  time?: number;
  start_time?: number;
  end_time?: number;
  azimuth?: number;
  elevation?: number;
  zoom?: number;
  padding?: number;
  fov?: number;
  explode?: number;
  explode_mode?: "radial" | "axial" | "vertical" | "horizontal";
  object_rotation?: [number, number, number];
  camera?: {
    position: [number, number, number];
    target: [number, number, number];
    up?: [number, number, number];
    projection?: "ortho" | "perspective";
    fov?: number;
    orthographic_height?: number;
    near?: number;
    far?: number;
  };
  transparent?: boolean;
  force?: boolean;
}

export interface InspectResponse {
  id: number;
  ok: true;
  elapsed_ms: number;
  info: Record<string, unknown>;
}

export interface RenderResponse {
  id: number;
  ok: true;
  outputs: string[];
  shots: number;
  adapter: string;
  device: "gpu" | "cpu";
  elapsed_ms: number;
  parts?: Array<{ part: number; node: number; name: string; color: string }>;
}

export interface ConvertRequest {
  input: string;
  output: string;
  material?: "sphere" | "table" | "drape" | "folds";
  material_index?: number;
  tiles?: number;
  height_map?: string;
  displacement?: number;
  force?: boolean;
}

export interface ConvertResponse {
  id: number;
  ok: true;
  output: string;
  bytes: number;
  elapsed_ms: number;
}

export class Frame3DPool {
  constructor(options?: Frame3DPoolOptions);
  inspect(input: string, options?: { fast?: boolean; timeoutMs?: number }): Promise<InspectResponse>;
  convert(request: ConvertRequest, options?: { timeoutMs?: number }): Promise<ConvertResponse>;
  render(request: RenderRequest, options?: { timeoutMs?: number }): Promise<RenderResponse>;
  close(): Promise<void>;
}
