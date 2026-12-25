// Frame3D v2 architecture diagram (wide horizontal layout for README)
<Diagram width={936} height={224} grid={4} title="Frame3D Architecture" className="font-sans">
  {/* 1. Entrypoints */}
  <Box id="entry" x={12} y={12} w={164} h={200} variant="panel">
    Entrypoints
    <Box id="cli" x={12} y={36} w={140} h={32} variant="default" className="rounded-md text-[12px]">
      CLI &amp; JSONL <code>batch</code>
    </Box>
    <Box id="http" x={12} y={76} w={140} h={32} variant="default" className="rounded-md text-[12px]">
      HTTP API (<code>serve</code>)
    </Box>
    <Box id="sdks" x={12} y={116} w={140} h={32} variant="default" className="rounded-md text-[12px]">
      C99 · Python · Node
    </Box>
    <Box id="thumb" x={12} y={156} w={140} h={32} variant="muted" className="rounded-md text-[11px]">
      Explorer / Linux thumbs
    </Box>
  </Box>

  {/* 2. Scene Pipeline */}
  <Box id="scene" x={212} y={12} w={224} h={200} variant="panel-blue">
    Scene Pipeline
    <Box id="importers" x={12} y={36} w={200} h={48} variant="blue" className="rounded-md text-[12px] leading-snug">
      <b>3D Importers</b><br /><small>glTF · OBJ · FBX · STL · PLY · 3MF · USD</small>
    </Box>
    <Box id="canonical" x={12} y={104} w={200} h={44} variant="default" className="rounded-md text-[12px] leading-snug">
      <b>Canonical glTF 2.0 Scene</b><br /><small>Framing · Camera · Clips · Nodes</small>
    </Box>
    <Box id="presets" x={12} y={156} w={200} h={32} variant="muted" className="rounded-md text-[11px]">
      JSON Presets · Stage · 17 Styles
    </Box>
    <Arrow from="importers@bottom" to="canonical@top" />
  </Box>

  {/* 3. Filament Renderer */}
  <Box id="filament" x={472} y={12} w={220} h={200} variant="panel-orange">
    Google Filament PBR
    <Text x={12} y={36} w={196} h={20} variant="label" className="justify-center text-[11px]">
      Offscreen renderer · auto fallback
    </Text>
    <Box id="gpu" x={12} y={64} w={196} h={56} variant="orange" className="rounded-md text-[12px] leading-snug">
      <b>Hardware GPU</b><br /><small>Vulkan · Apple Metal</small>
    </Box>
    <Box id="cpu" x={12} y={132} w={196} h={56} variant="default" className="rounded-md text-[12px] leading-snug">
      <b>Software CPU</b><br /><small>Mesa llvmpipe · SwiftShader</small>
    </Box>
  </Box>

  {/* 4. Outputs */}
  <Box id="outputs" x={728} y={12} w={196} h={200} variant="panel-green">
    Outputs
    <Box id="stills" x={12} y={36} w={172} h={32} variant="green" className="rounded-md text-[12px]">
      PNG · WebP · JPEG · GIF
    </Box>
    <Box id="anim" x={12} y={76} w={172} h={32} variant="green" className="rounded-md text-[12px]">
      Anim WebP · MP4 · WebM
    </Box>
    <Box id="data" x={12} y={116} w={172} h={32} variant="default" className="rounded-md text-[12px]">
      EXR / PFM Depth · Masks
    </Box>
    <Box id="meta" x={12} y={156} w={172} h={32} variant="muted" className="rounded-md text-[11px]">
      GLB · JSON Metadata
    </Box>
  </Box>

  {/* Main left-to-right pipeline connectors */}
  <Arrow from="entry@right" to="scene@left" />
  <Arrow from="scene@right" to="filament@left" />
  <Arrow from="filament@right" to="outputs@left" />
</Diagram>
