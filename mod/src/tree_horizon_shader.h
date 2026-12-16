#pragma once

#include "dlss_skin_shader.h"

namespace tree_horizon_shader {

// Match the observed instanced, shadowed Realtree trunk vertex layout.
// The depth pass bends the instance origin before measuring LOD distance and
// assembling world position. Both consumers must use the same curved origin.
inline dlss_skin_shader::Words MatchDepthHorizon(const void* bytes, size_t size) {
    using namespace dlss_skin_shader;
    if (!bytes || size < 32 || size > 262144) return {};
    const char* raw = static_cast<const char*>(bytes);
    constexpr char material[] = "RealtreeTrunk";
    if (std::search(raw, raw + size, std::begin(material), std::end(material)) == raw + size) return {};

    auto chunks = Parse(bytes, size);
    auto* code = Find(chunks, Code);
    auto* reflection = Find(chunks, Tag('R','D','E','F'));
    if (!code || !reflection) return {};
    const auto* names = reinterpret_cast<const char*>(reflection->data());
    const auto* end = names + reflection->size() * sizeof(uint32_t);
    const auto reflected = [&](const char* name) {
        return std::search(names, end, name, name + strlen(name) + 1) != end;
    };
    if (!reflected("RealtreeTrunk") || !reflected("ViewportShaderParameterProvider") ||
        !reflected("_CurvedHorizonFactors") ||
        (!reflected("SingleSliceShadowProjectionMatrix") && !reflected("_ShadowProjectionMatrix")))
        return {};

    Program p;
    if (!Decode(*code, p) || p.version != 0x10040 || !p.temps || p.temps >= 4096) return {};
    // dcl_constantbuffer cb1[58]. The stock curved variant declares 60 rows.
    auto constants = std::find(p.decls.begin(), p.decls.end(), Words{0x04000059, 0x208e46, 1, 58});
    if (constants == p.decls.end()) return {};

    const Words distance{0x09000000, 0x1000e2, 0, 0x101906, 6, 0x80208906, 0x41, 1, 47};
    const Words localZ{0x05000036, 0x100012, 2, 0x10002a, 1};
    const Words originZ{0x05000036, 0x100022, 2, 0x10102a, 6};
    const Words worldZ{0x0a00000f, 0x100042, 2, 0x100046, 2, 0x4002, 0x3f800000, 0x3f800000, 0, 0};
    auto lod = std::find(p.body.begin(), p.body.end(), distance);
    if (lod == p.body.end() || std::find(lod + 1, p.body.end(), distance) != p.body.end()) return {};
    const Words vertical[] = {localZ, originZ, worldZ};
    auto height = std::search(lod + 1, p.body.end(), std::begin(vertical), std::end(vertical));
    if (height == p.body.end() || std::search(height + 1, p.body.end(), std::begin(vertical),
                                            std::end(vertical)) != p.body.end()) return {};

    const unsigned r = p.temps++;
    // Stock depth arithmetic: distance from the eye to v6, then a clamped
    // quadratic bend using _CurvedHorizonFactors at cb1[59].
    const Words curvature[] = {
        {0x09000000, 0x100072, r, 0x80101246, 0x41, 6, 0x208246, 1, 45}, // add r.xyz, -v6.xyzx, eye.xyzx
        {0x07000010, 0x100012, r, 0x100246, r, 0x100246, r},             // dp3 r.x, r.xyzx, r.xyzx
        {0x0500004b, 0x100012, r, 0x10000a, r},                         // sqrt r.x, r.x
        {0x09000000, 0x100012, r, 0x10000a, r, 0x8020800a, 0x41, 1, 59}, // add r.x, r.x, -factors.x
        {0x08002038, 0x100012, r, 0x10000a, r, 0x20801a, 1, 59},       // mul_sat r.x, r.x, factors.y
        {0x0b000032, 0x100022, r, 0x10000a, r, 0x20802a, 1, 59, 0x20803a, 1, 59},
        {0x07000038, 0x100012, r, 0x10000a, r, 0x10000a, r},             // mul r.x, r.x, r.x
        {0x0a000032, 0x100012, r, 0x8010001a, 0x41, r, 0x10000a, r, 0x10102a, 6},
        {0x05000036, 0x100042, r, 0x10000a, r},                         // mov r.z, curved height
        {0x05000036, 0x100032, r, 0x101046, 6},                         // mov r.xy, v6.xyxx
    };
    (*constants)[3] = 60;
    (*lod)[3] = 0x100906; // r.xxyz
    (*lod)[4] = r;
    (*(height + 1))[3] = 0x10002a; // r.z
    (*(height + 1))[4] = r;
    p.body.insert(lod, std::begin(curvature), std::end(curvature));
    *code = Encode(p);
    return Assemble(chunks);
}
}
