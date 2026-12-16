#pragma once

#include "dlss_skin_shader.h"

namespace tree_fog_shader {
constexpr unsigned PlayerSlot = 10;

// Match the stock trunk sequence that projects a camera-relative vector and
// then measures its length for FogValues. Replace only the vector for DP3.
inline dlss_skin_shader::Words PlayerDistance(const void* bytes, size_t size) {
    using namespace dlss_skin_shader;
    constexpr auto Reflection = Tag('R','D','E','F');
    auto chunks = Parse(bytes, size);
    auto* reflection = Find(chunks, Reflection);
    auto* code = Find(chunks, Code);
    if (!reflection || !code || code->empty() || (*code)[0] != 0x10040) return {};
    const auto* text = reinterpret_cast<const char*>(reflection->data());
    const auto contains = [&](const char* name) {
        const auto end = text + reflection->size() * 4;
        return std::search(text, end, name, name + strlen(name) + 1) != end;
    };
    if (!contains("RealtreeTrunk") || !contains("_FogValues") ||
        !contains("_CameraPosition_DistanceScale")) return {};

    Program program;
    if (!Decode(*code, program) || program.temps == 0 || program.temps >= 4096) return {};
    for (const auto& decl : program.decls)
        if ((decl[0] & 0x7ff) == Constant && (decl.size() != 4 || decl[2] == PlayerSlot)) return {};

    auto& body = program.body;
    size_t match = body.size();
    for (size_t i = 6; i + 2 < body.size(); ++i) {
        const auto& dot = body[i];
        const auto& root = body[i + 1];
        const auto& fog = body[i + 2];
        const auto& eye = body[i - 6];
        if (dot.size() != 7 || dot[0] != 0x07000010 || dot[3] != 0x100246 ||
            dot[3] != dot[5] || dot[4] != dot[6] ||
            root.size() != 5 || root[0] != 0x0500004b ||
            root[1] != dot[1] || root[2] != dot[2] || root[4] != dot[2] ||
            fog.size() != 11 || fog[0] != 0x0b002032 ||
            fog[1] != dot[1] || fog[2] != dot[2] || fog[3] != root[3] || fog[4] != dot[2] ||
            fog[5] != 0x20800a || fog[6] != 1 || fog[7] != 51 ||
            fog[8] != 0x20801a || fog[9] != 1 || fog[10] != 51 ||
            eye.size() != 9 || eye[0] != 0x09000000 || eye[1] != 0x100072 ||
            eye[2] != dot[4] || eye[3] != 0x100246 || eye[4] == eye[2] ||
            eye[5] != 0x80208246 || eye[6] != 0x41 || eye[7] != 1 || eye[8] != 45)
            continue;
        bool clip = body[i - 5] == Words{0x05000036, 0x100082, dot[4], 0x4001, 0x3f800000};
        for (unsigned j = 0; j < 4 && clip; ++j)
            clip = body[i - 4 + j] == Words{0x08000011, 0x102002u | (0x10u << j),
                                        0, 0x100e46, dot[4], 0x208e46, 1, j};
        if (!clip) continue;
        if (match != body.size()) return {};
        match = i;
    }
    if (match == body.size()) return {};

    auto subtractPlayer = body[match - 6];
    const unsigned temp = program.temps++;
    subtractPlayer[2] = temp;
    subtractPlayer[7] = PlayerSlot;
    subtractPlayer[8] = 0;
    body[match][4] = body[match][6] = temp;
    body.insert(body.begin() + match, std::move(subtractPlayer));
    program.decls.emplace_back(Words{0x04000059, 0x208e46, PlayerSlot, 1});
    *code = Encode(program);
    return Assemble(chunks);
}

// A/B only the sun visibility reads for the trunk material. Use the
// texture's reflected binding since its slot varies by material permutation.
inline dlss_skin_shader::Words Unshadowed(const void* bytes, size_t size) {
    using namespace dlss_skin_shader;
    auto chunks = Parse(bytes, size);
    auto* reflection = Find(chunks, Tag('R','D','E','F'));
    auto* code = Find(chunks, Code);
    if (!reflection || reflection->size() < 4 || !code || code->empty() || (*code)[0] != 0x40) return {};
    const auto* text = reinterpret_cast<const char*>(reflection->data());
    const size_t length = reflection->size() * 4;
    const uint32_t count = (*reflection)[2], table = (*reflection)[3];
    if (table % 4 || table > length || count > (length - table) / 32) return {};
    bool trunk = false, lighting = false;
    int shadow = -1;
    for (unsigned i = 0; i < count; ++i) {
        const auto* binding = reflection->data() + table / 4 + 8 * i;
        const auto name = binding[0], type = binding[1], slot = binding[5];
        if (name >= length || !memchr(text + name, 0, length - name)) return {};
        const auto* label = text + name;
        trunk |= type == 0 && strcmp(label, "RealtreeTrunk") == 0;
        lighting |= type == 0 && strcmp(label, "NewLightingDataProvider") == 0;
        if (type == 2 && strcmp(label, "ShadowSampler") == 0 && slot < 128) shadow = int(slot);
    }
    if (!trunk || !lighting || shadow < 0) return {};
    Program program;
    if (!Decode(*code, program)) return {};
    constexpr unsigned CompareSample = 70, CompareSampleLodZero = 71;
    bool changed = false;
    for (auto& instruction : program.body) {
        const auto opcode = instruction[0] & 0x7ff;
        if (opcode != CompareSample && opcode != CompareSampleLodZero) continue;
        size_t first = 1;
        auto token = instruction[0];
        while (token & 0x80000000u) {
            if (first >= instruction.size()) return {};
            token = instruction[first++];
        }
        const Registers unchanged;
        size_t resource = first;
        if (!RemapOperand(instruction, resource, unchanged) || resource != first + 2 ||
            !RemapOperand(instruction, resource, unchanged) || resource + 1 >= instruction.size()) return {};
        if (((instruction[resource] >> 12) & 255u) != 7u ||
            (instruction[resource] & 0xfff00000u) != 0x00100000u) return {};
        if (instruction[resource + 1] != unsigned(shadow)) continue;

        // A comparison result of one means fully lit. Leave the remaining
        // material lighting, fog and cascade math just as it was.
        instruction = {0x05000036, instruction[first], instruction[first + 1], 0x4001, 0x3f800000};
        changed = true;
    }
    if (!changed) return {};
    *code = Encode(program);
    return Assemble(chunks);
}
}
