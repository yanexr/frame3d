#include "importer.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <stdexcept>

namespace frame3d::importers {
namespace {

using nlohmann::json;

void pad_to_4(std::vector<std::uint8_t>& buf, std::uint8_t pad_byte) {
    while (buf.size() % 4 != 0) buf.push_back(pad_byte);
}

void write_u32_le(std::vector<std::uint8_t>& out, std::uint32_t v) {
    out.push_back(static_cast<std::uint8_t>(v & 0xffu));
    out.push_back(static_cast<std::uint8_t>((v >> 8) & 0xffu));
    out.push_back(static_cast<std::uint8_t>((v >> 16) & 0xffu));
    out.push_back(static_cast<std::uint8_t>((v >> 24) & 0xffu));
}

template<typename T>
std::size_t append_view(std::vector<std::uint8_t>& bin, json& buffer_views,
                        std::span<const T> data, int target = 0) {
    pad_to_4(bin, 0);
    const std::size_t offset = bin.size();
    const std::size_t byte_len = data.size() * sizeof(T);
    bin.resize(offset + byte_len);
    if (byte_len > 0) std::memcpy(bin.data() + offset, data.data(), byte_len);
    json view{{"buffer", 0}, {"byteOffset", offset}, {"byteLength", byte_len}};
    if (target != 0) view["target"] = target;
    buffer_views.push_back(std::move(view));
    return buffer_views.size() - 1;
}

std::pair<std::array<float, 3>, std::array<float, 3>> compute_vec3_minmax(
    const std::vector<std::array<float, 3>>& values) {
    std::array<float, 3> lo{
        std::numeric_limits<float>::infinity(),
        std::numeric_limits<float>::infinity(),
        std::numeric_limits<float>::infinity()};
    std::array<float, 3> hi{
        -std::numeric_limits<float>::infinity(),
        -std::numeric_limits<float>::infinity(),
        -std::numeric_limits<float>::infinity()};
    for (const auto& p : values) {
        for (int k = 0; k < 3; ++k) {
            lo[k] = std::min(lo[k], p[k]);
            hi[k] = std::max(hi[k], p[k]);
        }
    }
    return {lo, hi};
}

} // namespace

std::vector<std::uint8_t> build_glb(const RawScene& scene) {
    std::vector<std::uint8_t> bin;
    json buffer_views = json::array();
    json accessors = json::array();
    json images_json = json::array();
    json textures_json = json::array();
    json materials_json = json::array();
    json meshes_json = json::array();
    json skins_json = json::array();
    json nodes_json = json::array();
    json animations_json = json::array();
    bool uses_webp = false;

    for (const auto& img : scene.images) {
        if (img.bytes.empty()) throw std::runtime_error("importer produced an empty image");
        const auto view_idx = append_view<std::uint8_t>(bin, buffer_views, img.bytes);
        images_json.push_back({{"bufferView", view_idx}, {"mimeType", img.mime_type}});
        if (img.mime_type == "image/webp") {
            uses_webp = true;
            textures_json.push_back({{"extensions", {{"EXT_texture_webp", {{"source", images_json.size() - 1}}}}}});
        } else {
            textures_json.push_back({{"source", images_json.size() - 1}});
        }
    }

    for (const auto& mat : scene.materials) {
        json pbr{
            {"baseColorFactor", mat.base_color},
            {"metallicFactor", std::clamp(mat.metallic, 0.0f, 1.0f)},
            {"roughnessFactor", std::clamp(mat.roughness, 0.04f, 1.0f)},
        };
        if (mat.base_color_texture) {
            pbr["baseColorTexture"] = {{"index", *mat.base_color_texture}};
        }
        if (mat.metallic_roughness_texture) {
            pbr["metallicRoughnessTexture"] = {{"index", *mat.metallic_roughness_texture}};
        }
        json entry{
            {"pbrMetallicRoughness", std::move(pbr)},
            {"doubleSided", mat.double_sided},
        };
        if (!mat.name.empty()) entry["name"] = mat.name;
        if (mat.normal_texture) entry["normalTexture"] = {{"index", *mat.normal_texture}};
        if (mat.occlusion_texture) entry["occlusionTexture"] = {{"index", *mat.occlusion_texture}};
        if (mat.emissive_texture) {
            entry["emissiveTexture"] = {{"index", *mat.emissive_texture}};
            const bool zero_emissive = mat.emissive[0] <= 0.0f && mat.emissive[1] <= 0.0f && mat.emissive[2] <= 0.0f;
            entry["emissiveFactor"] = zero_emissive ? std::array<float, 3>{1.0f, 1.0f, 1.0f} : mat.emissive;
        } else if (mat.emissive[0] > 0.0f || mat.emissive[1] > 0.0f || mat.emissive[2] > 0.0f) {
            entry["emissiveFactor"] = mat.emissive;
        }
        if (mat.alpha_mode != "OPAQUE") {
            entry["alphaMode"] = mat.alpha_mode;
            if (mat.alpha_mode == "MASK") entry["alphaCutoff"] = mat.alpha_cutoff;
        }
        materials_json.push_back(std::move(entry));
    }

    for (const auto& mesh : scene.meshes) {
        json primitives = json::array();
        for (const auto& prim : mesh.primitives) {
            if (prim.positions.empty()) continue;
            const auto [min_v, max_v] = compute_vec3_minmax(prim.positions);
            const auto pos_view = append_view<std::array<float, 3>>(bin, buffer_views, prim.positions, 34962);
            const auto pos_acc = accessors.size();
            accessors.push_back({
                {"bufferView", pos_view},
                {"componentType", 5126},
                {"count", prim.positions.size()},
                {"type", "VEC3"},
                {"min", {min_v[0], min_v[1], min_v[2]}},
                {"max", {max_v[0], max_v[1], max_v[2]}},
            });
            json attributes{{"POSITION", pos_acc}};

            if (prim.normals.size() == prim.positions.size()) {
                const auto norm_view = append_view<std::array<float, 3>>(bin, buffer_views, prim.normals, 34962);
                const auto norm_acc = accessors.size();
                accessors.push_back({
                    {"bufferView", norm_view},
                    {"componentType", 5126},
                    {"count", prim.normals.size()},
                    {"type", "VEC3"},
                });
                attributes["NORMAL"] = norm_acc;
            }
            if (prim.uvs.size() == prim.positions.size()) {
                const auto uv_view = append_view<std::array<float, 2>>(bin, buffer_views, prim.uvs, 34962);
                const auto uv_acc = accessors.size();
                accessors.push_back({
                    {"bufferView", uv_view},
                    {"componentType", 5126},
                    {"count", prim.uvs.size()},
                    {"type", "VEC2"},
                });
                attributes["TEXCOORD_0"] = uv_acc;
            }
            if (prim.colors.size() == prim.positions.size()) {
                const auto col_view = append_view<std::array<std::uint8_t, 4>>(bin, buffer_views, prim.colors, 34962);
                const auto col_acc = accessors.size();
                accessors.push_back({
                    {"bufferView", col_view},
                    {"componentType", 5121},
                    {"normalized", true},
                    {"count", prim.colors.size()},
                    {"type", "VEC4"},
                });
                attributes["COLOR_0"] = col_acc;
            }
            if (prim.joints.size() == prim.positions.size() && prim.weights.size() == prim.positions.size()) {
                const auto j_view = append_view<std::array<std::uint16_t, 4>>(bin, buffer_views, prim.joints, 34962);
                const auto j_acc = accessors.size();
                accessors.push_back({
                    {"bufferView", j_view},
                    {"componentType", 5123},
                    {"count", prim.joints.size()},
                    {"type", "VEC4"},
                });
                const auto w_view = append_view<std::array<float, 4>>(bin, buffer_views, prim.weights, 34962);
                const auto w_acc = accessors.size();
                accessors.push_back({
                    {"bufferView", w_view},
                    {"componentType", 5126},
                    {"count", prim.weights.size()},
                    {"type", "VEC4"},
                });
                attributes["JOINTS_0"] = j_acc;
                attributes["WEIGHTS_0"] = w_acc;
            }

            json pjson{{"attributes", std::move(attributes)}};
            if (!prim.indices.empty()) {
                const auto idx_view = append_view<std::uint32_t>(bin, buffer_views, prim.indices, 34963);
                const auto idx_acc = accessors.size();
                accessors.push_back({
                    {"bufferView", idx_view},
                    {"componentType", 5125},
                    {"count", prim.indices.size()},
                    {"type", "SCALAR"},
                });
                pjson["indices"] = idx_acc;
            }
            if (!prim.targets.empty()) {
                json targets = json::array();
                for (const auto& tgt : prim.targets) {
                    if (tgt.position_deltas.size() != prim.positions.size()) continue;
                    const auto [tmin, tmax] = compute_vec3_minmax(tgt.position_deltas);
                    const auto dp_view = append_view<std::array<float, 3>>(bin, buffer_views, tgt.position_deltas, 34962);
                    const auto dp_acc = accessors.size();
                    accessors.push_back({
                        {"bufferView", dp_view},
                        {"componentType", 5126},
                        {"count", tgt.position_deltas.size()},
                        {"type", "VEC3"},
                        {"min", {tmin[0], tmin[1], tmin[2]}},
                        {"max", {tmax[0], tmax[1], tmax[2]}},
                    });
                    json tjson{{"POSITION", dp_acc}};
                    if (tgt.normal_deltas.size() == prim.positions.size()) {
                        const auto dn_view = append_view<std::array<float, 3>>(bin, buffer_views, tgt.normal_deltas, 34962);
                        const auto dn_acc = accessors.size();
                        accessors.push_back({
                            {"bufferView", dn_view},
                            {"componentType", 5126},
                            {"count", tgt.normal_deltas.size()},
                            {"type", "VEC3"},
                        });
                        tjson["NORMAL"] = dn_acc;
                    }
                    targets.push_back(std::move(tjson));
                }
                if (!targets.empty()) pjson["targets"] = std::move(targets);
            }
            if (prim.material) pjson["material"] = *prim.material;
            if (prim.mode != 4) pjson["mode"] = prim.mode;
            primitives.push_back(std::move(pjson));
        }
        json mjson{{"primitives", std::move(primitives)}};
        if (!mesh.name.empty()) mjson["name"] = mesh.name;
        if (!mesh.morph_weights.empty()) mjson["weights"] = mesh.morph_weights;
        meshes_json.push_back(std::move(mjson));
    }

    for (const auto& skin : scene.skins) {
        if (skin.joints.empty()) continue;
        json sjson{{"joints", skin.joints}};
        if (!skin.name.empty()) sjson["name"] = skin.name;
        if (skin.inverse_bind_matrices.size() == skin.joints.size()) {
            const auto ibm_view = append_view<std::array<float, 16>>(bin, buffer_views, skin.inverse_bind_matrices);
            const auto ibm_acc = accessors.size();
            accessors.push_back({
                {"bufferView", ibm_view},
                {"componentType", 5126},
                {"count", skin.inverse_bind_matrices.size()},
                {"type", "MAT4"},
            });
            sjson["inverseBindMatrices"] = ibm_acc;
        }
        skins_json.push_back(std::move(sjson));
    }

    for (const auto& node : scene.nodes) {
        json njson = json::object();
        if (!node.name.empty()) njson["name"] = node.name;
        if (node.mesh) njson["mesh"] = *node.mesh;
        if (node.skin) njson["skin"] = *node.skin;
        if (!node.children.empty()) njson["children"] = node.children;
        if (node.matrix) {
            constexpr std::array<float, 16> kIdent = {
                1, 0, 0, 0,  0, 1, 0, 0,  0, 0, 1, 0,  0, 0, 0, 1};
            if (*node.matrix != kIdent) njson["matrix"] = *node.matrix;
        } else {
            if (node.translation != std::array<float, 3>{0.0f, 0.0f, 0.0f}) njson["translation"] = node.translation;
            if (node.rotation != std::array<float, 4>{0.0f, 0.0f, 0.0f, 1.0f}) njson["rotation"] = node.rotation;
            if (node.scale != std::array<float, 3>{1.0f, 1.0f, 1.0f}) njson["scale"] = node.scale;
        }
        nodes_json.push_back(std::move(njson));
    }

    for (const auto& clip : scene.clips) {
        json samplers = json::array();
        json channels = json::array();
        for (const auto& ch : clip.channels) {
            if (ch.times.empty() || ch.values.empty()) continue;
            const auto t_view = append_view<float>(bin, buffer_views, ch.times);
            const auto t_acc = accessors.size();
            accessors.push_back({
                {"bufferView", t_view},
                {"componentType", 5126},
                {"count", ch.times.size()},
                {"type", "SCALAR"},
                {"min", {ch.times.front()}},
                {"max", {ch.times.back()}},
            });
            const auto v_view = append_view<float>(bin, buffer_views, ch.values);
            const auto v_acc = accessors.size();
            const std::string out_type = ch.path == "rotation" ? "VEC4"
                : (ch.path == "weights" ? "SCALAR" : "VEC3");
            const std::size_t out_count = ch.path == "weights" ? ch.values.size() : ch.times.size();
            accessors.push_back({
                {"bufferView", v_view},
                {"componentType", 5126},
                {"count", out_count},
                {"type", out_type},
            });
            const auto sampler_idx = samplers.size();
            samplers.push_back({{"input", t_acc}, {"output", v_acc}, {"interpolation", "LINEAR"}});
            channels.push_back({{"sampler", sampler_idx}, {"target", {{"node", ch.node}, {"path", ch.path}}}});
        }
        if (!channels.empty()) {
            json ajson{{"samplers", std::move(samplers)}, {"channels", std::move(channels)}};
            if (!clip.name.empty()) ajson["name"] = clip.name;
            animations_json.push_back(std::move(ajson));
        }
    }

    pad_to_4(bin, 0);
    json root_scene{{"nodes", scene.roots}};
    if (!scene.name.empty()) root_scene["name"] = scene.name;

    json doc{
        {"asset", {{"version", "2.0"}, {"generator", "Frame3D"}}},
        {"scene", 0},
        {"scenes", json::array({std::move(root_scene)})},
        {"nodes", std::move(nodes_json)},
        {"meshes", std::move(meshes_json)},
        {"buffers", json::array({{{"byteLength", bin.size()}}})},
        {"bufferViews", std::move(buffer_views)},
        {"accessors", std::move(accessors)},
    };
    if (!materials_json.empty()) doc["materials"] = std::move(materials_json);
    if (!images_json.empty()) doc["images"] = std::move(images_json);
    if (!textures_json.empty()) doc["textures"] = std::move(textures_json);
    if (!skins_json.empty()) doc["skins"] = std::move(skins_json);
    if (!animations_json.empty()) doc["animations"] = std::move(animations_json);
    if (uses_webp) doc["extensionsUsed"] = json::array({"EXT_texture_webp"});

    const std::string json_str = doc.dump();
    std::vector<std::uint8_t> manifest(json_str.begin(), json_str.end());
    pad_to_4(manifest, ' ');

    const std::uint32_t total_len = static_cast<std::uint32_t>(
        12 + 8 + manifest.size() + (bin.empty() ? 0 : 8 + bin.size()));
    std::vector<std::uint8_t> glb;
    glb.reserve(total_len);
    glb.insert(glb.end(), {'g', 'l', 'T', 'F'});
    write_u32_le(glb, 2);
    write_u32_le(glb, total_len);
    write_u32_le(glb, static_cast<std::uint32_t>(manifest.size()));
    glb.insert(glb.end(), {'J', 'S', 'O', 'N'});
    glb.insert(glb.end(), manifest.begin(), manifest.end());
    if (!bin.empty()) {
        write_u32_le(glb, static_cast<std::uint32_t>(bin.size()));
        glb.insert(glb.end(), {'B', 'I', 'N', '\0'});
        glb.insert(glb.end(), bin.begin(), bin.end());
    }
    return glb;
}

} // namespace frame3d::importers
