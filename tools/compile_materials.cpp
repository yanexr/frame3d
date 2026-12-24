#include <filament/Engine.h>
#include <filament/MaterialEnums.h>
#include <filamat/MaterialBuilder.h>
#include <libdeflate.h>

extern "C" {
std::size_t ZSTD_compressBound(std::size_t srcSize);
std::size_t ZSTD_compress(void* dst, std::size_t dstCapacity, const void* src, std::size_t srcSize, int compressionLevel);
unsigned ZSTD_isError(std::size_t code);
}

#include <cstdint>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

using filamat::MaterialBuilder;
using UniformType = filamat::MaterialBuilder::UniformType;
using filament::BlendingMode;
using filament::backend::CullingMode;
using filament::Shading;
using filament::UserVariantFilterBit;
using filament::VertexAttribute;

struct MaterialSpec {
    std::string name;
    filamat::Package pkg;
};

constexpr filament::UserVariantFilterMask kBaseVariantFilter =
    static_cast<filament::UserVariantFilterMask>(UserVariantFilterBit::FOG) |
    static_cast<filament::UserVariantFilterMask>(UserVariantFilterBit::STE) |
    static_cast<filament::UserVariantFilterMask>(UserVariantFilterBit::SSR);

void init_builder(MaterialBuilder& b, const char* name,
                  filament::UserVariantFilterMask filter = kBaseVariantFilter) {
    b.name(name)
        .platform(MaterialBuilder::Platform::DESKTOP)
#if defined(__APPLE__)
        .targetApi(MaterialBuilder::TargetApi::METAL)
#else
        .targetApi(MaterialBuilder::TargetApi::VULKAN)
#endif
        .optimization(MaterialBuilder::Optimization::SIZE)
        .variantFilter(filter);
}

int gzip_file(const char* in_path, const char* out_path) {
    std::ifstream in(in_path, std::ios::binary | std::ios::ate);
    if (!in) throw std::runtime_error(std::string("cannot read ") + in_path);
    const auto size = static_cast<std::size_t>(in.tellg());
    in.seekg(0);
    std::vector<std::uint8_t> raw(size);
    if (size && !in.read(reinterpret_cast<char*>(raw.data()), static_cast<std::streamsize>(size))) {
        throw std::runtime_error(std::string("failed reading ") + in_path);
    }
    std::unique_ptr<libdeflate_compressor, decltype(&libdeflate_free_compressor)> comp(
        libdeflate_alloc_compressor(12), libdeflate_free_compressor);
    if (!comp) throw std::runtime_error("could not allocate libdeflate compressor");
    std::vector<std::uint8_t> gz(libdeflate_gzip_compress_bound(comp.get(), raw.size()));
    const std::size_t out_len = libdeflate_gzip_compress(comp.get(), raw.data(), raw.size(), gz.data(), gz.size());
    if (!out_len) throw std::runtime_error("gzip compression failed");
    std::ofstream out(out_path, std::ios::binary | std::ios::trunc);
    if (!out) throw std::runtime_error(std::string("cannot write ") + out_path);
    out.write(reinterpret_cast<const char*>(gz.data()), static_cast<std::streamsize>(out_len));
    if (!out) throw std::runtime_error(std::string("failed writing ") + out_path);
    std::cout << "gzipped " << in_path << ": " << raw.size() << " -> " << out_len << " bytes\n";
    return 0;
}

MaterialSpec build_material(const char* name, MaterialBuilder& builder, utils::JobSystem& js) {
    auto pkg = builder.build(js);
    if (!pkg.isValid() || pkg.getSize() == 0) {
        throw std::runtime_error(std::string("failed to compile Filament material: ") + name);
    }
    return {name, std::move(pkg)};
}

} // namespace

int main(int argc, char** argv) try {
    if (argc == 4 && std::string_view(argv[1]) == "--gzip") {
        return gzip_file(argv[2], argv[3]);
    }
    if (argc != 3) {
        std::cerr << "usage: frame3d_matc <out.hpp> <out.cpp> | --gzip <in> <out>\n";
        return 1;
    }

    MaterialBuilder::init();
    auto* engine = filament::Engine::Builder().backend(filament::Engine::Backend::NOOP).build();
    if (!engine) throw std::runtime_error("failed to create NOOP Filament engine");
    auto& js = engine->getJobSystem();

    std::vector<MaterialSpec> materials;

    // 1. Clay / Sculpture / Brushed Metal lit override material
    {
        MaterialBuilder b;
        init_builder(b, "frame3d_clay");
        b.shading(Shading::LIT)
            .blending(BlendingMode::OPAQUE)
            .doubleSided(true)
            .specularAntiAliasing(true)
            .parameter("baseColor", UniformType::FLOAT3)
            .parameter("roughness", UniformType::FLOAT)
            .parameter("metallic", UniformType::FLOAT)
            .parameter("reflectance", UniformType::FLOAT)
            .material(R"GLSL(
void material(inout MaterialInputs material) {
    prepareMaterial(material);
    material.baseColor = vec4(materialParams.baseColor, 1.0);
    material.roughness = materialParams.roughness;
    material.metallic = materialParams.metallic;
    material.reflectance = materialParams.reflectance;
}
)GLSL");
        materials.push_back(build_material("clay", b, js));
    }

    // 2. World-space normals visualizer (Shading::LIT + emissive bypasses exposure and gives smooth normals + skin/morphs)
    {
        MaterialBuilder b;
        init_builder(b, "frame3d_normals");
        b.shading(Shading::LIT)
            .blending(BlendingMode::OPAQUE)
            .doubleSided(true)
            .material(R"GLSL(
void material(inout MaterialInputs material) {
    prepareMaterial(material);
    vec3 n = normalize(getWorldNormalVector());
    vec3 rgb = clamp(n * 0.5 + 0.5, 0.0, 1.0);
    material.baseColor = vec4(0.0, 0.0, 0.0, 1.0);
    material.roughness = 1.0;
    material.metallic = 0.0;
    material.reflectance = 0.0;
    material.emissive = vec4(rgb, 0.0);
}
)GLSL");
        materials.push_back(build_material("normals", b, js));
    }

    // 3. Stylized cel/toon shading with crisp 3-band ramp + rim light (uses LIT for smooth world normal/view vectors)
    {
        MaterialBuilder b;
        init_builder(b, "frame3d_toon");
        b.shading(Shading::LIT)
            .blending(BlendingMode::OPAQUE)
            .doubleSided(true)
            .parameter("baseColor", UniformType::FLOAT3)
            .parameter("rimColor", UniformType::FLOAT3)
            .parameter("lightDir", UniformType::FLOAT3)
            .material(R"GLSL(
void material(inout MaterialInputs material) {
    prepareMaterial(material);
    vec3 N = normalize(getWorldNormalVector());
    vec3 V = normalize(getWorldViewVector());
    vec3 L = normalize(materialParams.lightDir);
    float ndotl = dot(N, L);
    float band1 = smoothstep(-0.08, 0.02, ndotl);
    float band2 = smoothstep(0.40, 0.48, ndotl);
    float shade = mix(0.24, 0.64, band1);
    shade = mix(shade, 1.00, band2);
    float hemi = mix(0.90, 1.06, N.y * 0.5 + 0.5);
    vec3 H = normalize(L + V);
    float spec = smoothstep(0.90, 0.94, max(dot(N, H), 0.0)) * 0.28 * band2;
    float fresnel = 1.0 - max(dot(N, V), 0.0);
    float rim = smoothstep(0.55, 0.72, fresnel) * smoothstep(-0.20, 0.50, ndotl) * 0.50;
    vec3 color = materialParams.baseColor * shade * hemi + materialParams.rimColor * (rim + spec);
    material.baseColor = vec4(0.0, 0.0, 0.0, 1.0);
    material.roughness = 1.0;
    material.metallic = 0.0;
    material.reflectance = 0.0;
    material.emissive = vec4(color, 0.0);
}
)GLSL");
        materials.push_back(build_material("toon", b, js));
    }

    // 4. Procedural UV checker for topology/UV inspection
    {
        MaterialBuilder b;
        init_builder(b, "frame3d_uv_checker");
        b.shading(Shading::LIT)
            .blending(BlendingMode::OPAQUE)
            .doubleSided(true)
            .require(VertexAttribute::UV0)
            .material(R"GLSL(
void material(inout MaterialInputs material) {
    prepareMaterial(material);
    vec2 uv = getUV0();
    vec2 cell = floor(uv * 16.0);
    float checker = mod(cell.x + cell.y, 2.0);
    vec2 quad = floor(fract(uv) * 2.0);
    vec3 tint = vec3(0.85, 0.88, 0.92);
    if (quad.x > 0.5 && quad.y < 0.5) tint = vec3(0.90, 0.68, 0.58);
    else if (quad.x < 0.5 && quad.y > 0.5) tint = vec3(0.60, 0.82, 0.72);
    else if (quad.x > 0.5 && quad.y > 0.5) tint = vec3(0.62, 0.74, 0.92);
    vec2 sub = abs(fract(uv * 16.0) - 0.5);
    float grid = smoothstep(0.45, 0.49, max(sub.x, sub.y));
    vec3 c = mix(tint * 0.35, tint, checker);
    c = mix(c, vec3(0.08), grid * 0.6);
    material.baseColor = vec4(c, 1.0);
    material.roughness = 0.68;
    material.metallic = 0.0;
}
)GLSL");
        materials.push_back(build_material("uv_checker", b, js));
    }

    // 5. Wireframe edge material
    {
        MaterialBuilder b;
        init_builder(b, "frame3d_wireframe");
        b.shading(Shading::UNLIT)
            .blending(BlendingMode::TRANSPARENT)
            .doubleSided(true)
            .parameter("color", UniformType::FLOAT4)
            .material(R"GLSL(
void material(inout MaterialInputs material) {
    prepareMaterial(material);
    float a = materialParams.color.a;
    material.baseColor = vec4(materialParams.color.rgb * a, a);
}
)GLSL");
        materials.push_back(build_material("wireframe", b, js));
    }

    // 6. Transparent shadow-catcher floor (shadowMultiplier requires UNLIT + TRANSPARENT in Filament)
    {
        MaterialBuilder b;
        init_builder(b, "frame3d_shadow_catcher");
        b.shading(Shading::UNLIT)
            .blending(BlendingMode::TRANSPARENT)
            .shadowMultiplier(true)
            .depthWrite(false)
            .require(VertexAttribute::UV0)
            .parameter("opacity", UniformType::FLOAT)
            .material(R"GLSL(
void material(inout MaterialInputs material) {
    prepareMaterial(material);
    vec2 p = getUV0() * 2.0 - 1.0;
    float fade = 1.0 - smoothstep(0.32, 0.88, length(p));
    material.baseColor = vec4(0.0, 0.0, 0.0, materialParams.opacity * fade * fade);
}
)GLSL");
        materials.push_back(build_material("shadow_catcher", b, js));
    }

    // 7. Physical matte/satin/glossy studio floor with real planar reflection + optional user albedo texture
    {
        MaterialBuilder b;
        init_builder(b, "frame3d_floor");
        b.shading(Shading::LIT)
            .blending(BlendingMode::FADE)
            .depthWrite(false)
            .specularAntiAliasing(true)
            .require(VertexAttribute::UV0)
            .parameter("baseColor", UniformType::FLOAT3)
            .parameter("roughness", UniformType::FLOAT)
            .parameter("metallic", UniformType::FLOAT)
            .parameter("clearCoat", UniformType::FLOAT)
            .parameter("clearCoatRoughness", UniformType::FLOAT)
            .parameter("stripColor", UniformType::FLOAT3)
            .parameter("stripRect", UniformType::FLOAT4)
            .parameter("reflectionStrength", UniformType::FLOAT)
            .parameter("useAlbedoMap", UniformType::INT)
            .parameter("uvRepeat", UniformType::FLOAT)
            .parameter("reflectionMap", MaterialBuilder::SamplerType::SAMPLER_2D, MaterialBuilder::SamplerFormat::FLOAT)
            .parameter("albedoMap", MaterialBuilder::SamplerType::SAMPLER_2D, MaterialBuilder::SamplerFormat::FLOAT)
            .material(R"GLSL(
void material(inout MaterialInputs material) {
    prepareMaterial(material);
    vec2 uv = getUV0();
    vec2 p = uv * 2.0 - 1.0;
    // Stay solid across the near and mid studio floor; roll off smoothly at the far 3D horizon.
    float fade = 1.0 - smoothstep(0.22, 0.96, length(p));
    fade = fade * fade;

    vec3 col = materialParams.baseColor;
    if (materialParams.useAlbedoMap != 0) {
        vec3 tex = texture(materialParams_albedoMap, uv * materialParams.uvRepeat).rgb;
        col *= tex;
    }

    material.baseColor = vec4(col * fade, fade);
    material.roughness = materialParams.roughness;
    material.metallic = materialParams.metallic;
    material.reflectance = 0.30;
    material.clearCoat = materialParams.clearCoat * fade;
    material.clearCoatRoughness = materialParams.clearCoatRoughness;

    vec3 glow = vec3(0.0);
    if (materialParams.stripColor.r + materialParams.stripColor.g + materialParams.stripColor.b > 0.0) {
        vec4 rect = materialParams.stripRect;
        vec2 d = abs((p * vec2(1.0, -1.0) - rect.xy) / max(rect.zw, vec2(0.0001)));
        float edge = max(d.x, d.y);
        float beam = 1.0 - smoothstep(0.76, 1.09, edge);
        float halo = exp(-1.5 * dot(d, d));
        glow = materialParams.stripColor * fade * (beam + 0.45 * halo);
        material.emissive = vec4(glow, 0.0);
    }
    if (materialParams.reflectionStrength > 0.001) {
        vec2 suv = getNormalizedViewportCoord().xy;
        vec4 refl = texture(materialParams_reflectionMap, clamp(suv, vec2(0.001), vec2(0.999)));
        vec3 n = getWorldNormalVector();
        vec3 v = getWorldViewVector();
        float ndotv = clamp(dot(n, v), 0.0, 1.0);
        float fresnel = mix(0.52, 1.0, pow(1.0 - ndotv, 2.2));
        // refl.rgb is premultiplied linear sRGB from the mirrored reflection pass.
        float w = materialParams.reflectionStrength * fresnel * fade;
        // The reflected silhouette occludes part of a bright floor even when
        // the subject is dark. Purely additive reflections disappear on white.
        material.baseColor.rgb *= 1.0 - w * refl.a;
        material.emissive = vec4(refl.rgb * w + glow * (1.0 - refl.a), 0.0);
    }
}
)GLSL");
        materials.push_back(build_material("floor", b, js));
    }

    // 8. Studio backdrop (radial pool, vertical sweep, or atmospheric FBM smoke/mist)
    {
        MaterialBuilder b;
        init_builder(b, "frame3d_backdrop");
        b.shading(Shading::UNLIT)
            .blending(BlendingMode::OPAQUE)
            .depthWrite(false)
            .depthCulling(false)
            .culling(CullingMode::NONE)
            .require(VertexAttribute::UV0)
            .parameter("colorA", UniformType::FLOAT3)
            .parameter("colorB", UniformType::FLOAT3)
            .parameter("mode", UniformType::INT)
            .parameter("falloff", UniformType::FLOAT)
            .material(R"GLSL(
float bhash(vec2 p) {
    return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453123);
}
float bnoise(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    vec2 u = f * f * (3.0 - 2.0 * f);
    return mix(
        mix(bhash(i + vec2(0.0, 0.0)), bhash(i + vec2(1.0, 0.0)), u.x),
        mix(bhash(i + vec2(0.0, 1.0)), bhash(i + vec2(1.0, 1.0)), u.x),
        u.y);
}
float bfbm(vec2 p) {
    float v = 0.0;
    float a = 0.5;
    mat2 rot = mat2(0.80, 0.60, -0.60, 0.80);
    for (int i = 0; i < 5; ++i) {
        v += a * bnoise(p);
        p = rot * p * 2.03 + vec2(17.1, 31.7);
        a *= 0.5;
    }
    return v;
}
void material(inout MaterialInputs material) {
    prepareMaterial(material);
    vec2 uv = getUV0();
    vec3 col;
    if (materialParams.mode == 1) {
        vec2 d = (uv - vec2(0.5, 0.48)) * vec2(1.42, 1.32);
        float t = clamp(pow(length(d), materialParams.falloff), 0.0, 1.0);
        col = mix(materialParams.colorA, materialParams.colorB, t);
    } else if (materialParams.mode == 3) {
        vec2 d = (uv - vec2(0.5, 0.44)) * vec2(1.38, 1.28);
        float radial = 1.0 - clamp(pow(length(d), materialParams.falloff), 0.0, 1.0);
        vec2 q = vec2(bfbm(uv * 2.6 + vec2(1.7, 9.2)), bfbm(uv * 2.6 + vec2(8.3, 2.8)));
        float wisps = bfbm(uv * 3.1 + 1.45 * q);
        float mist = smoothstep(0.22, 0.82, wisps);
        float lift = clamp(radial * 0.72 + radial * mist * 0.68 + mist * 0.14 * (1.0 - uv.y * 0.45), 0.0, 1.0);
        col = mix(materialParams.colorB, materialParams.colorA, lift);
    } else if (materialParams.mode == 4) {
        // Dramatic architectural vertical light slit / softbox doorway backlight
        float x = abs(uv.x - 0.60);
        float core = 1.0 - smoothstep(0.18, 0.21, x);
        float halo = exp(-pow(x / 0.24, 1.75)) * 0.72;
        float ceiling = smoothstep(0.72, 0.76, uv.y);
        float floor_mask = smoothstep(0.04, 0.26, uv.y);
        float slit = clamp((core * 1.05 + halo * 0.48) * (1.0 - ceiling * 0.99) * mix(0.65, 1.0, floor_mask), 0.0, 1.0);
        // Subtle warm bloom intensity boost in the luminous core
        vec3 lit = mix(materialParams.colorB, materialParams.colorA * 1.8, slit);
        col = lit;
    } else {
        float t = clamp(pow(uv.y, materialParams.falloff), 0.0, 1.0);
        col = mix(materialParams.colorA, materialParams.colorB, t);
    }
    material.baseColor = vec4(col, 1.0);
}
)GLSL");
        materials.push_back(build_material("backdrop", b, js));
    }

    // 9. Exact flat unlit part-ID segmentation mask (zero lighting, zero specular, double-sided)
    {
        MaterialBuilder b;
        init_builder(b, "frame3d_flat");
        b.shading(Shading::UNLIT)
            .blending(BlendingMode::OPAQUE)
            .doubleSided(true)
            .parameter("baseColor", UniformType::FLOAT3)
            .material(R"GLSL(
void material(inout MaterialInputs material) {
    prepareMaterial(material);
    material.baseColor = vec4(materialParams.baseColor, 1.0);
}
)GLSL");
        materials.push_back(build_material("flat", b, js));
    }

    // 10. Smoked Crystal / Architectural X-Ray Glass (industrial exploded views & internal inspection)
    {
        MaterialBuilder b;
        init_builder(b, "frame3d_xray");
        b.shading(Shading::LIT)
            .blending(BlendingMode::TRANSPARENT)
            .depthWrite(false)
            .doubleSided(true)
            .parameter("baseColor", UniformType::FLOAT3)
            .parameter("rimColor", UniformType::FLOAT3)
            .material(R"GLSL(
void material(inout MaterialInputs material) {
    prepareMaterial(material);
    vec3 n = normalize(getWorldNormalVector());
    vec3 v = normalize(getWorldViewVector());
    float ndv = abs(dot(n, v));
    float fresnel = pow(1.0 - ndv, 2.0);
    // Smoked optical glass: translucent crystal interior with crisp high-contrast grazing silhouette edges.
    float alpha = clamp(0.18 + fresnel * 0.74, 0.16, 0.90);
    vec3 col = mix(materialParams.baseColor, materialParams.rimColor, fresnel * 0.75);
    material.baseColor = vec4(col * alpha, alpha);
    material.roughness = 0.08;
    material.metallic = 0.35;
    material.reflectance = 0.9;
    material.clearCoat = 0.9;
    material.clearCoatRoughness = 0.06;
    material.emissive = vec4(materialParams.rimColor * (pow(1.0 - ndv, 3.6) * 0.18), 0.0);
}
)GLSL");
        materials.push_back(build_material("xray", b, js));
    }

    // 11. Automotive Class-A Curvature Zebra Stripes (reflect(-V, N) reflection bands)
    {
        MaterialBuilder b;
        init_builder(b, "frame3d_zebra");
        b.shading(Shading::LIT)
            .blending(BlendingMode::OPAQUE)
            .doubleSided(true)
            .parameter("frequency", UniformType::FLOAT)
            .material(R"GLSL(
void material(inout MaterialInputs material) {
    prepareMaterial(material);
    vec3 n = normalize(getWorldNormalVector());
    vec3 v = normalize(getWorldViewVector());
    vec3 r = reflect(-v, n);
    float s = sin(r.y * materialParams.frequency * 3.14159265 + r.x * 1.4);
    float fw = max(fwidth(s), 0.04);
    float stripe = smoothstep(-fw, fw, s);
    float shade = mix(0.06, 0.94, stripe);
    // Subtle grazing depth cue so form stays readable
    float ndv = abs(dot(n, v));
    vec3 col = vec3(shade) * mix(0.82, 1.0, ndv);
    material.baseColor = vec4(0.0, 0.0, 0.0, 1.0);
    material.roughness = 1.0;
    material.metallic = 0.0;
    material.reflectance = 0.0;
    material.emissive = vec4(col, 0.0);
}
)GLSL");
        materials.push_back(build_material("zebra", b, js));
    }

    // 12. Analytical ZBrush-style Sculpting Matcap (warm studio wax/ceramic/chrome lobe)
    {
        MaterialBuilder b;
        init_builder(b, "frame3d_matcap");
        b.shading(Shading::LIT)
            .blending(BlendingMode::OPAQUE)
            .doubleSided(true)
            .parameter("baseColor", UniformType::FLOAT3)
            .parameter("camRight", UniformType::FLOAT3)
            .parameter("camUp", UniformType::FLOAT3)
            .material(R"GLSL(
void material(inout MaterialInputs material) {
    prepareMaterial(material);
    vec3 n = normalize(getWorldNormalVector());
    vec3 v = normalize(getWorldViewVector());
    float nx = dot(n, normalize(materialParams.camRight));
    float ny = dot(n, normalize(materialParams.camUp));
    float nz = clamp(dot(n, v), 0.0, 1.0);
    vec3 nv = normalize(vec3(nx, ny, max(nz, 0.001)));

    // Key highlight, soft subsurface wrap, cool bottom bounce, and studio rim
    vec3 keyDir = normalize(vec3(0.45, 0.62, 0.64));
    vec3 fillDir = normalize(vec3(-0.65, 0.25, 0.55));
    float diff = clamp(dot(nv, keyDir) * 0.58 + 0.42, 0.0, 1.0);
    float wrap = pow(clamp((dot(nv, keyDir) + 0.55) / 1.55, 0.0, 1.0), 1.4);
    float spec1 = pow(max(dot(nv, normalize(keyDir + vec3(0.0, 0.0, 1.0))), 0.0), 38.0);
    float spec2 = pow(max(dot(nv, normalize(fillDir + vec3(0.0, 0.0, 1.0))), 0.0), 14.0);
    float rim = pow(1.0 - nz, 3.0) * smoothstep(-0.3, 0.7, ny);

    vec3 deep = materialParams.baseColor * vec3(0.24, 0.16, 0.14);
    vec3 mid = materialParams.baseColor;
    vec3 col = mix(deep, mid, diff) * (0.72 + 0.35 * wrap);
    col += vec3(1.0, 0.94, 0.88) * spec1 * 0.75;
    col += vec3(0.70, 0.80, 0.95) * spec2 * 0.20;
    col += vec3(0.95, 0.90, 0.86) * rim * 0.38;

    material.baseColor = vec4(0.0, 0.0, 0.0, 1.0);
    material.roughness = 1.0;
    material.metallic = 0.0;
    material.reflectance = 0.0;
    material.emissive = vec4(col, 0.0);
}
)GLSL");
        materials.push_back(build_material("matcap", b, js));
    }

    // 13. Linear camera Z packed into 24 bits for readback without a floating-point target.
    {
        MaterialBuilder b;
        init_builder(b, "frame3d_depth");
        b.shading(Shading::UNLIT)
            .blending(BlendingMode::OPAQUE)
            .doubleSided(true)
            .parameter("camFwd", UniformType::FLOAT3)
            .parameter("nearFar", UniformType::FLOAT2)
            .material(R"GLSL(
void material(inout MaterialInputs material) {
    prepareMaterial(material);
    // Use getWorldPosition() - getWorldCameraPosition() so Filament's floating worldOrigin cancels out exactly.
    vec3 toFrag = getWorldPosition() - getWorldCameraPosition();
    float z = dot(toFrag, materialParams.camFwd);
    float denom = max(materialParams.nearFar.y - materialParams.nearFar.x, 1e-12);
    // Use the entire clip interval so a sampled hull cannot truncate measurements,
    // including skinned or morphed geometry. Reserve zero for background.
    float d = clamp((z - materialParams.nearFar.x) / denom, 0.0, 1.0);
    float code = 1.0 + round(d * 16777214.0);
    material.baseColor = vec4(floor(code / 65536.0), mod(floor(code / 256.0), 256.0),
                              mod(code, 256.0), 255.0) / 255.0;
}
)GLSL");
        materials.push_back(build_material("depth", b, js));
    }

    // 14. Rotated cubemap skybox (matches IndirectLight::setRotation when --env-rotation is non-zero).
    {
        MaterialBuilder b;
        init_builder(b, "frame3d_skybox");
        b.shading(Shading::UNLIT)
            .blending(BlendingMode::OPAQUE)
            .depthWrite(false)
            .depthCulling(false)
            .culling(CullingMode::NONE)
            .require(VertexAttribute::UV0)
            .parameter("envMap", MaterialBuilder::SamplerType::SAMPLER_CUBEMAP, MaterialBuilder::SamplerFormat::FLOAT)
            .parameter("camFwd", UniformType::FLOAT3)
            .parameter("camRight", UniformType::FLOAT3)
            .parameter("camUp", UniformType::FLOAT3)
            .parameter("rotSinCos", UniformType::FLOAT2)
            .parameter("intensityScale", UniformType::FLOAT)
            .material(R"GLSL(
void material(inout MaterialInputs material) {
    prepareMaterial(material);
    vec2 uv = getUV0();
    vec2 ndc = vec2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
    vec3 wdir = normalize(materialParams.camFwd + materialParams.camRight * ndc.x + materialParams.camUp * ndc.y);
    float c = materialParams.rotSinCos.x;
    float s = materialParams.rotSinCos.y;
    vec3 dir = vec3(c * wdir.x - s * wdir.z, wdir.y, s * wdir.x + c * wdir.z);
    vec3 col = textureLod(materialParams_envMap, dir, 0.0).rgb * materialParams.intensityScale;
    material.baseColor = vec4(col, 1.0);
}
)GLSL");
        materials.push_back(build_material("skybox", b, js));
    }

    // Pack all precompiled material packages into ONE solid ZSTD-19 archive.
    // Because all lit materials share ~95% identical Filament PBR SPIR-V boilerplate,
    // solid cross-material compression shrinks 1.04 MB -> ~90 KB (~91% reduction!).
    struct SliceSpec {
        std::string name;
        std::size_t offset = 0;
        std::size_t size = 0;
    };
    std::vector<SliceSpec> slices;
    slices.reserve(materials.size());
    std::vector<std::uint8_t> solid_raw;
    for (const auto& m : materials) {
        const auto* bytes = m.pkg.getData();
        const std::size_t sz = m.pkg.getSize();
        slices.push_back({m.name, solid_raw.size(), sz});
        solid_raw.insert(solid_raw.end(), bytes, bytes + sz);
    }
    std::vector<std::uint8_t> solid_zstd(ZSTD_compressBound(solid_raw.size()));
    const std::size_t csz = ZSTD_compress(solid_zstd.data(), solid_zstd.size(), solid_raw.data(), solid_raw.size(), 19);
    if (ZSTD_isError(csz)) throw std::runtime_error("ZSTD_compress failed on material archive");
    solid_zstd.resize(csz);
    std::cout << "solid ZSTD-19 material archive (" << slices.size() << " materials): "
              << solid_raw.size() << " -> " << solid_zstd.size() << " bytes\n";

    // Emit header
    {
        std::ofstream hpp(argv[1]);
        if (!hpp) throw std::runtime_error(std::string("cannot write ") + argv[1]);
        hpp << "#pragma once\n#include <cstddef>\n#include <cstdint>\n#include <span>\n\n"
               "namespace frame3d::materials {\n\n"
               "struct Blob {\n"
               "    std::size_t offset;\n"
               "    std::size_t size;\n"
               "};\n\n"
               "std::span<const std::uint8_t> decompress(Blob blob);\n\n";
        for (const auto& s : slices) {
            hpp << "Blob " << s.name << "_blob() noexcept;\n";
        }
        hpp << "\n} // namespace frame3d::materials\n";
    }

    // Emit source
    {
        std::ofstream cpp(argv[2]);
        if (!cpp) throw std::runtime_error(std::string("cannot write ") + argv[2]);
        cpp << "#include \"" << argv[1] << "\"\n#include <stdexcept>\n#include <vector>\n\n"
               "extern \"C\" {\n"
               "std::size_t ZSTD_decompress(void* dst, std::size_t dstCapacity, const void* src, std::size_t compressedSize);\n"
               "unsigned ZSTD_isError(std::size_t code);\n"
               "}\n\n"
               "namespace frame3d::materials {\nnamespace {\n\n"
               "constexpr std::size_t kRawArchiveSize = " << solid_raw.size() << ";\n"
               "constexpr std::uint8_t kSolidArchive[" << solid_zstd.size() << "] = {\n";
        for (std::size_t i = 0; i < solid_zstd.size(); ++i) {
            if (i % 16 == 0) cpp << "    ";
            cpp << static_cast<unsigned>(solid_zstd[i]) << ",";
            if (i % 16 == 15 || i + 1 == solid_zstd.size()) cpp << "\n";
        }
        cpp << "};\n\n"
               "const std::vector<std::uint8_t>& unpack_once() {\n"
               "    static const std::vector<std::uint8_t> unpacked = [] {\n"
               "        std::vector<std::uint8_t> out(kRawArchiveSize);\n"
               "        const std::size_t rc = ZSTD_decompress(out.data(), out.size(), kSolidArchive, sizeof(kSolidArchive));\n"
               "        if (ZSTD_isError(rc) || rc != kRawArchiveSize) {\n"
               "            throw std::runtime_error(\"corrupt embedded material archive\");\n"
               "        }\n"
               "        return out;\n"
               "    }();\n"
               "    return unpacked;\n"
               "}\n\n"
               "} // namespace\n\n"
               "std::span<const std::uint8_t> decompress(Blob blob) {\n"
               "    const auto& buf = unpack_once();\n"
               "    return {buf.data() + blob.offset, blob.size};\n"
               "}\n\n";
        for (const auto& s : slices) {
            cpp << "Blob " << s.name << "_blob() noexcept { return {" << s.offset << ", " << s.size << "}; }\n";
        }
        cpp << "\n} // namespace frame3d::materials\n";
    }

    filament::Engine::destroy(&engine);
    MaterialBuilder::shutdown();
    return 0;
} catch (const std::exception& error) {
    std::cerr << "frame3d_matc: " << error.what() << '\n';
    return 1;
}
