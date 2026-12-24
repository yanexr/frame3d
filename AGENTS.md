# Frame3D

Build the fastest, lightest, and most efficient way to turn 3D assets into high-quality renders, animations, and metadata at scale.

## Core Principles

- **Performance first:** Optimize relentlessly for low cold-start latency, maximum warm throughput, low memory usage, and minimal binary/container size. Verify changes against real models (`bench/compare/`) and reject bloat that does not earn its cost.
- **GPU when available, CPU first-class:** Use Vulkan (Windows/Linux) or Metal (macOS) when a GPU is present, and run cleanly on CPU Vulkan (`llvmpipe` / SwiftShader) without requiring a display or GPU driver.
- **Data over code:** Keep presets, lighting, and camera moves as composable JSON data (`presets/`), separate from the renderer core.
- **Untrusted inputs:** Treat every 3D file, archive, and HTTP request as untrusted. E.g. enforce path containment, dimension/vertex/file limits, and clear error messages.
- **Minimalism & clean boundaries:** Keep interfaces (CLI, batch, HTTP, C99 ABI, bindings, desktop thumbnailers) thin on top of the core library. Retain targeted tests for visual output, formats, security, and APIs.
