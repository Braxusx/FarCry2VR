#pragma once

#include <windows.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <string>
#include <vector>

namespace dlss_skin_shader {

using Words = std::vector<uint32_t>;
using Bytes = std::vector<uint8_t>;
constexpr uint32_t Tag(char a, char b, char c, char d) {
    return uint32_t(a) | (uint32_t(b) << 8) | (uint32_t(c) << 16) | (uint32_t(d) << 24);
}
constexpr auto Dxbc = Tag('D','X','B','C'), In = Tag('I','S','G','N'), Out = Tag('O','S','G','N');
constexpr auto Code = Tag('S','H','D','R');
constexpr unsigned PriorWorldSlot = 11, PriorCameraSlot = 12, PriorSkinSlot = 13;
constexpr unsigned PriorClipRegister = 14, CurrentClipRegister = 15;
// Shader Model 4 token values from DirectX-Headers' D3D12TokenizedProgramFormat.hpp.
enum Opcode : unsigned { Dot4 = 17, Custom = 53, Ret = 62, RetConditional = 63, Constant = 89,
                         PixelInput = 98, Output = 101, Temps = 104 };
enum Operand : unsigned { Temp = 0, Input = 1, RegisterOutput = 2, Immediate = 4, CBuffer = 8 };

struct Chunk { uint32_t tag; Words data; };

inline std::vector<Chunk> Parse(const void* data, size_t size) {
    if (size < 32 || size > 262144 || size % 4) return {};
    Words shader(size / 4);
    memcpy(shader.data(), data, size);
    if (shader[0] != Dxbc || shader[5] != 1 || shader[6] != size || shader[7] > 32 ||
        shader.size() < 8 + shader[7]) return {};
    std::vector<Chunk> chunks;
    for (unsigned i = 0; i < shader[7]; ++i) {
        const unsigned offset = shader[8 + i];
        if (offset % 4 || offset > size - 8) return {};
        const unsigned k = offset / 4, length = shader[k + 1];
        if (length % 4 || length > size - offset - 8) return {};
        chunks.push_back({shader[k], Words(shader.begin() + k + 2, shader.begin() + k + 2 + length / 4)});
    }
    return chunks;
}

inline Words* Find(std::vector<Chunk>& chunks, uint32_t tag) {
    for (auto& c : chunks) if (c.tag == tag) return &c.data;
    return nullptr;
}

inline bool Sign(Words& shader) {
    // Retail DXBC uses the MD5 compression state with DXBC-specific final blocks.
    // The padding layout is documented by the open-source DirectXShaderCompiler DxilHash code.
    struct Md5 { uint32_t count[2], state[4]; uint8_t pending[64], digest[16]; };
    using Init = void (WINAPI*)(Md5*);
    using Update = void (WINAPI*)(Md5*, const void*, unsigned);
    static const auto dll = GetModuleHandleW(L"ntdll.dll");
    static const auto init = reinterpret_cast<Init>(GetProcAddress(dll, "MD5Init"));
    static const auto update = reinterpret_cast<Update>(GetProcAddress(dll, "MD5Update"));
    if (!init || !update) return false;
    Md5 ctx{};
    init(&ctx);
    const auto* body = reinterpret_cast<const uint8_t*>(shader.data() + 5);
    const unsigned size = unsigned((shader.size() - 5) * 4), tail = size % 64;
    const uint32_t bits = size * 8, end = (bits >> 2) | 1;
    update(&ctx, body, size - tail);
    std::array<uint8_t, 64> block{};
    if (tail >= 56) {
        memcpy(block.data(), body + size - tail, tail);
        block[tail] = 0x80;
        update(&ctx, block.data(), 64);
        block.fill(0);
        memcpy(block.data(), &bits, 4);
    } else {
        memcpy(block.data(), &bits, 4);
        memcpy(block.data() + 4, body + size - tail, tail);
        block[4 + tail] = 0x80;
    }
    memcpy(block.data() + 60, &end, 4);
    update(&ctx, block.data(), 64);
    memcpy(shader.data() + 1, ctx.state, 16);
    return true;
}

inline Words Assemble(const std::vector<Chunk>& chunks) {
    Words shader(8 + chunks.size());
    shader[0] = Dxbc; shader[5] = 1; shader[7] = unsigned(chunks.size());
    for (unsigned i = 0; i < chunks.size(); ++i) {
        const auto& c = chunks[i];
        shader[8 + i] = unsigned(shader.size() * 4);
        shader.push_back(c.tag);
        shader.push_back(unsigned(c.data.size() * 4));
        shader.insert(shader.end(), c.data.begin(), c.data.end());
    }
    shader[6] = unsigned(shader.size() * 4);
    return Sign(shader) ? shader : Words{};
}

struct SignatureEntry { std::string semantic; uint32_t index, system, type, reg, masks; };
inline bool ReadSignature(const Words& chunk, std::vector<SignatureEntry>& signature) {
    if (chunk.size() < 2 || chunk[1] != 8 || chunk[0] > (chunk.size() - 2) / 6) return false;
    const auto* raw = reinterpret_cast<const char*>(chunk.data());
    for (unsigned i = 0; i < chunk[0]; ++i) {
        const auto* e = chunk.data() + 2 + i * 6;
        const auto size = chunk.size() * 4;
        if (e[0] >= size || !memchr(raw + e[0], 0, size - e[0])) return false;
        signature.push_back({raw + e[0],e[1],e[2],e[3],e[4],e[5]});
    }
    return true;
}

inline Words WriteSignature(const std::vector<SignatureEntry>& signature) {
    Words words(2 + signature.size() * 6);
    words[0] = unsigned(signature.size()); words[1] = 8;
    Bytes strings;
    for (unsigned i = 0; i < signature.size(); ++i) {
        const auto& s = signature[i];
        auto* e = words.data() + 2 + i * 6;
        e[0] = unsigned(words.size() * 4 + strings.size());
        e[1] = s.index; e[2] = s.system; e[3] = s.type; e[4] = s.reg; e[5] = s.masks;
        strings.insert(strings.end(), s.semantic.c_str(), s.semantic.c_str() + s.semantic.size() + 1);
    }
    const auto prefix = words.size();
    words.resize(prefix + (strings.size() + 3) / 4);
    memcpy(words.data() + prefix, strings.data(), strings.size());
    return words;
}

inline bool AppendClips(Words& sig, bool input) {
    std::vector<SignatureEntry> signature;
    if (!ReadSignature(sig, signature)) return false;
    for (const auto& e : signature) {
        if (e.reg >= PriorClipRegister ||
            (!_stricmp(e.semantic.c_str(), "TEXCOORD") && e.index >= PriorClipRegister)) return false;
    }
    const auto masks = input ? 0x0f0fu : 0x000fu;
    signature.push_back({"TEXCOORD",PriorClipRegister,0,3,PriorClipRegister,masks});
    signature.push_back({"TEXCOORD",CurrentClipRegister,0,3,CurrentClipRegister,masks});
    sig = WriteSignature(signature);
    return true;
}

struct Program {
    uint32_t version = 0;
    unsigned temps = 0;
    std::vector<Words> decls, body;
};
inline bool Decode(const Words& code, Program& p) {
    if (code.size() < 3 || code[1] != code.size() || (code[0] & 0xffff) != 0x40) return false;
    p.version = code[0];
    for (size_t i = 2; i < code.size();) {
        const unsigned opcode = code[i] & 0x7ff;
        const auto count = opcode == Custom && i + 1 < code.size() ? code[i + 1] : ((code[i] >> 24) & 127);
        if (!count || count > code.size() - i || opcode == RetConditional || (opcode == Ret && i + count != code.size()))
            return false;
        auto& group = (opcode >= 88 && opcode <= 106) || opcode == Custom ? p.decls : p.body;
        if (opcode == Temps && count == 2) p.temps = code[i + 1];
        else group.emplace_back(code.begin() + i, code.begin() + i + count);
        i += count;
    }
    return !p.body.empty() && (p.body.back()[0] & 0x7ff) == Ret;
}

inline Words Encode(const Program& p) {
    Words code{p.version, 0};
    for (const auto& inst : p.decls) code.insert(code.end(), inst.begin(), inst.end());
    if (p.temps) { code.push_back((2u << 24) | Temps); code.push_back(p.temps); }
    for (const auto& inst : p.body) code.insert(code.end(), inst.begin(), inst.end());
    code[1] = unsigned(code.size());
    return code;
}

struct Registers {
    unsigned tempOffset = 0;
    std::array<int, 16> input, output, cb;
    Registers() { input.fill(-1); output.fill(-1); cb.fill(-1); }
};

inline bool RemapOperand(Words& instruction, size_t& cursor, const Registers& slots, unsigned depth = 0) {
    if (cursor >= instruction.size() || depth > 2) return false;
    const auto token = instruction[cursor++];
    const unsigned type = (token >> 12) & 255, dimensions = (token >> 20) & 3;
    uint32_t extension = token;
    while (extension & 0x80000000u) {
        if (cursor >= instruction.size()) return false;
        extension = instruction[cursor++];
    }
    if (type == Immediate) {
        cursor += (token & 3) == 2 ? 4 : 1;
        return cursor <= instruction.size();
    }
    for (unsigned i = 0; i < dimensions; ++i) {
        const unsigned form = (token >> (22 + i * 3)) & 7;
        if (form == 0 || form == 3) {
            if (cursor >= instruction.size()) return false;
            auto& idx = instruction[cursor++];
            if (i == 0) {
                const auto* map = type == Input ? &slots.input : type == RegisterOutput ? &slots.output :
                                  type == CBuffer ? &slots.cb : nullptr;
                if (type == Temp) idx += slots.tempOffset;
                if (map && idx < map->size() && (*map)[idx] >= 0) idx = unsigned((*map)[idx]);
            }
        }
        if (form == 2 || form == 3) {
            if (!RemapOperand(instruction, cursor, slots, depth + 1)) return false;
        } else if (form != 0) return false;
    }
    return true;
}

inline bool RemapInstruction(Words& inst, const Registers& slots) {
    size_t cursor = 1;
    auto opcode = inst[0];
    while (opcode & 0x80000000u) {
        if (cursor >= inst.size()) return false;
        opcode = inst[cursor++];
    }
    while (cursor < inst.size()) if (!RemapOperand(inst, cursor, slots)) return false;
    return true;
}

struct NativeLayout { unsigned skinSlot, worldColumn; };
inline NativeLayout Layout(const void* data, size_t length) {
    if (length < 32) return {};
    const auto* hash = static_cast<const uint8_t*>(data) + 4;
    // GOG draw variants measured in Pala. Unknown native programs use the regular guide.
    static constexpr uint8_t digests[][16] = {
        {0x83,0xc4,0xea,0xe0,0xbb,0x27,0x6f,0xee,0x6c,0x8f,0xc7,0x59,0x03,0xc6,0x2d,0x15},
        {0x12,0x0e,0xcf,0xc9,0x09,0x6c,0xe6,0x8a,0xae,0x39,0x42,0x1c,0x0a,0xb8,0xc5,0xf0},
        {0x46,0x24,0x78,0x37,0x6c,0x4d,0xfe,0x59,0xf7,0x10,0xf2,0xac,0x0d,0x48,0xbd,0xe3},
        {0x15,0x47,0x94,0xf0,0x26,0x89,0x17,0x43,0x2b,0xcb,0xa1,0xa3,0xb6,0xa8,0x29,0x89},
        {0xdf,0xf8,0x17,0xea,0xc5,0x3f,0x91,0xc1,0x89,0x33,0xc1,0x34,0x45,0x7b,0x5d,0xe4},
    };
    for (unsigned i = 0; i < std::size(digests); ++i)
        if (!memcmp(hash, digests[i], 16)) return {i < 2 ? 3u : 2u, i == 0 ? 14u : 1u};
    return {};
}

inline Words Vertex(const void* data, size_t size, NativeLayout layout) {
    if (!layout.skinSlot) return {};
    auto chunks = Parse(data, size);
    auto* code = Find(chunks, Code);
    auto* output = Find(chunks, Out);
    Program p;
    if (!code || !output || !Decode(*code, p) || p.version != 0x10040 || !AppendClips(*output, false)) return {};
    Registers prior, current;
    prior.cb[0] = PriorWorldSlot; prior.cb[1] = PriorCameraSlot; prior.cb[layout.skinSlot] = PriorSkinSlot;
    prior.output[0] = PriorClipRegister; current.output[0] = CurrentClipRegister;
    std::vector<Words> add;
    for (const auto& inst : p.decls) {
        if ((inst[0] & 0x7ff) != Constant || inst.size() != 4) continue;
        if (inst[2] >= PriorWorldSlot) return {};
        if (prior.cb[inst[2]] < 0) continue;
        auto clone = inst;
        clone[2] = unsigned(prior.cb[inst[2]]);
        add.push_back(std::move(clone));
    }
    if (add.size() != 3) return {};
    for (auto& inst : add) p.decls.push_back(std::move(inst));
    p.decls.push_back({(3u << 24) | Output, 0x001020f2, PriorClipRegister});
    p.decls.push_back({(3u << 24) | Output, 0x001020f2, CurrentClipRegister});
    add.clear();
    std::vector<Words> native;
    constexpr uint32_t outputOperand = 0x00102002, outputMask = 0xffffff0f;
    unsigned clipComponents = 0;
    for (const auto& inst : p.body) {
        bool position = (inst[0] & 0x7ff) == Dot4 && inst.size() > 2 &&
                        (inst[1] & outputMask) == outputOperand && inst[2] == 0;
        native.push_back(inst);
        if (clipComponents != 15) {
            auto clone = inst;
            if (!RemapInstruction(clone, prior)) return {};
            add.push_back(std::move(clone));
        }
        if (position) {
            clipComponents |= (inst[1] >> 4) & 15;
            auto copy = inst;
            if (!RemapInstruction(copy, current)) return {};
            native.push_back(std::move(copy));
        }
    }
    if (clipComponents != 15) return {};
    // Run before native instructions so the same temporary registers can be reused.
    add.insert(add.end(), native.begin(), native.end());
    p.body = std::move(add);
    *code = Encode(p);
    return Assemble(chunks);
}

inline Words Pixel(const void* data, size_t size, const void* extra, size_t extraSize) {
    auto chunks = Parse(data, size), donor = Parse(extra, extraSize);
    auto* code = Find(chunks, Code);
    auto* input = Find(chunks, In);
    auto* output = Find(chunks, Out);
    auto* extraCode = Find(donor, Code);
    std::vector<SignatureEntry> sig;
    Program p, q;
    if (!code || !input || !output || !extraCode || !Decode(*code, p) || !Decode(*extraCode, q) ||
        p.version != 0x40 || q.version != p.version || !ReadSignature(*output, sig) ||
        sig.size() != 1 || sig[0].reg != 0 || _stricmp(sig[0].semantic.c_str(), "SV_Target") ||
        !AppendClips(*input, true)) return {};
    sig.push_back({"SV_Target",1,0,3,1,15});
    *output = WriteSignature(sig);
    Registers slots;
    slots.tempOffset = p.temps;
    slots.input[0] = PriorClipRegister; slots.input[1] = CurrentClipRegister;
    slots.output[0] = 1; slots.output[1] = 1;
    for (auto& decl : q.decls) {
        const unsigned opcode = decl[0] & 0x7ff;
        if ((opcode != PixelInput && opcode != Output) || !RemapInstruction(decl, slots)) return {};
        p.decls.push_back(std::move(decl));
    }
    p.temps += q.temps;
    q.body.pop_back();
    for (auto& inst : q.body) if (!RemapInstruction(inst, slots)) return {};
    p.body.insert(p.body.end() - 1, q.body.begin(), q.body.end());
    *code = Encode(p);
    return Assemble(chunks);
}

inline constexpr char MotionPS[] = R"(
float4 main(float4 previous : TEXCOORD14, float4 current : TEXCOORD15) : SV_Target1 {
    float2 oldNdc = previous.xy / max(previous.w, 1e-6);
    float2 mv = (oldNdc - current.xy / max(current.w, 1e-6)) * float2(0.5,-0.5);
    bool valid = min(previous.w, current.w) > 1e-6 && all(abs(oldNdc) <= 1.0) &&
                 previous.z >= 0 && previous.z <= previous.w;
    // Mark a newly exposed animated surface even when its previous projection is unusable.
    return valid ? float4(mv, current.w, previous.w) : float4(0, 0, max(0, current.w), -1);
}
)";
}
