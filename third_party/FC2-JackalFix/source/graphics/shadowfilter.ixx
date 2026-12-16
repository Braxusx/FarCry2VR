module;

#include <common.hxx>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <vector>
#include <d3d9.h>
#include <d3d10.h>

export module shadowfilter;

import common;
import dunia;
import logging;
import settings;
import shadowresolution;

// The sun shadow receivers filter with eight compare taps at fixed texel offsets, so the penumbra shrinks past
// the 2048 cascade. Receivers are rewritten on creation: the taps keep their 2048 spacing and each spreads over
// four samples. Shadow Filtering's sharp setting samples the kernel centre alone.
// The stock receivers also switch cascades at a hard edge, so the outer band of each cascade fades into the next.

using Tokens = std::vector<uint32_t>;

// SM4 opcodes.
static constexpr uint32_t nOpAdd = 0;
static constexpr uint32_t nOpAnd = 1;
static constexpr uint32_t nOpDiv = 14;
static constexpr uint32_t nOpDp4 = 17;
static constexpr uint32_t nOpElse = 18;
static constexpr uint32_t nOpEndIf = 21;
static constexpr uint32_t nOpGe = 29;
static constexpr uint32_t nOpIf = 31;
static constexpr uint32_t nOpLt = 49;
static constexpr uint32_t nOpMad = 50;
static constexpr uint32_t nOpMin = 51;
static constexpr uint32_t nOpMax = 52;
static constexpr uint32_t nOpCustomData = 53;
static constexpr uint32_t nOpMov = 54;
static constexpr uint32_t nOpMovc = 55;
static constexpr uint32_t nOpMul = 56;
static constexpr uint32_t nOpOr = 60;
static constexpr uint32_t nOpResInfo = 61;
static constexpr uint32_t nOpSampleCmpLevelZero = 71;
static constexpr uint32_t nOpSqrt = 75;
static constexpr uint32_t nOpDclConstantBuffer = 89;
static constexpr uint32_t nOpDclTemps = 104;

// Opcode token: opcode in bits 0..10, length in 24..30.
static constexpr uint32_t nOpcodeMask = 0x7FF;
static constexpr uint32_t nSaturate = 1u << 13;
static constexpr uint32_t nIfNonZero = 1u << 18;
static constexpr uint32_t nExtended = 0x80000000;

// Sample controls extended token: texel offsets u and v as signed 4 bit fields.
static constexpr uint32_t nExtendedTypeMask = 0x3F;
static constexpr uint32_t nExtendedSampleControls = 1;

// Operand modifier extended token: modifier from bit 6.
static constexpr uint32_t nExtendedModifier = 1;
static constexpr uint32_t nModifierNegate = 1;
static constexpr uint32_t nModifierAbsolute = 2;

// Operand token fields.
static constexpr uint32_t nOneComponent = 1;
static constexpr uint32_t nFourComponents = 2;
static constexpr uint32_t nSwizzleMode = 1u << 2;
static constexpr uint32_t nSelectMode = 2u << 2;
static constexpr uint32_t nTypeTemp = 0;
static constexpr uint32_t nTypeImmediate = 4;
static constexpr uint32_t nTypeResource = 7;
static constexpr uint32_t nTypeConstantBuffer = 8;
static constexpr uint32_t nOneIndex = 1u << 20;
static constexpr uint32_t nTwoIndices = 2u << 20;

// The slot the receivers read the filter mode from, past the engine's own.
static constexpr uint32_t nFilterSlot = 13;

// NewLightingDataProvider registers. Slice scale and offset: uv scale in xy, offset in zw, one per cascade.
static constexpr char szLightingBuffer[] = "NewLightingDataProvider";
static constexpr uint32_t nSliceScaleOffsets = 14;
static constexpr uint32_t nCascadeRanges = 17; // outer edge of cascade i in component i + 1
static constexpr uint32_t nCascadeScale = 18;  // xy on the positive side, zw on the negative
static constexpr uint32_t nSliceDepthScales = 22;
static constexpr uint32_t nSliceDepthOffsets = 23;
static constexpr uint32_t nCascadeDepthRanges = 24; // first cascade's near and far, then the second's
static constexpr uint32_t nLightingRegisters = 25;

// The outer fifth of a cascade, by box and by depth range, fades into the next.
static constexpr float fBlendBand = 0.2f;

// RDEF chunk: resource bindings of 32 bytes, name offset first, type at +4, bind slot at +20.
static constexpr size_t nRdefResourceCount = 8;
static constexpr size_t nRdefResourceTable = 12;
static constexpr size_t nRdefBindingSize = 32;
static constexpr size_t nRdefBindingType = 4;
static constexpr size_t nRdefBindingSlot = 20;
static constexpr uint32_t nBindingConstantBuffer = 0;
static constexpr uint32_t nNoSlot = 0xFFFFFFFF;

// DXBC container header.
static constexpr size_t nChecksumOffset = 4;
static constexpr size_t nHashedFrom = 20;
static constexpr size_t nTotalSizeOffset = 24;
static constexpr size_t nChunkCountOffset = 28;
static constexpr size_t nChunkTableOffset = 32;

// The cascade size the stock kernel was tuned at.
static constexpr float fStockCascade = 2048.0f;

// ShadowFiltering: 0 sharp, 1 soft.
static constexpr int32_t nFilterSharp = 0;
static std::atomic<int32_t> nShadowFiltering{ 1 };

// The stock kernel, in texels.
struct TexelOffset
{
    int32_t x;
    int32_t y;
};

static constexpr TexelOffset StockKernel[]
{
    { -1, -1 }, { 1, -1 }, { -1, 1 }, { 1, 1 }, { -2, 0 }, { 2, 0 }, { 0, -2 }, { 0, 2 },
};

// Container checksum: MD5 rounds over everything past the hash, with the container's own padding.

static uint32_t RotateLeft(uint32_t x, uint32_t n)
{
    return (x << n) | (x >> (32 - n));
}

static void HashBlock(std::array<uint32_t, 4>& state, const uint8_t* pBlock)
{
    static constexpr uint32_t Shifts[4][4]
    {
        { 7, 12, 17, 22 }, { 5, 9, 14, 20 }, { 4, 11, 16, 23 }, { 6, 10, 15, 21 },
    };
    static const auto Sines = []()
    {
        std::array<uint32_t, 64> table{};
        for (size_t i = 0; i < table.size(); i++)
            table[i] = static_cast<uint32_t>(std::fabs(std::sin(static_cast<double>(i + 1))) * 4294967296.0);
        return table;
    }();

    uint32_t m[16];
    std::memcpy(m, pBlock, sizeof(m));

    auto [a, b, c, d] = state;
    for (uint32_t i = 0; i < 64; i++)
    {
        uint32_t f;
        uint32_t g;
        if (i < 16)
        {
            f = (b & c) | (~b & d);
            g = i;
        }
        else if (i < 32)
        {
            f = (d & b) | (~d & c);
            g = (5 * i + 1) % 16;
        }
        else if (i < 48)
        {
            f = b ^ c ^ d;
            g = (3 * i + 5) % 16;
        }
        else
        {
            f = c ^ (b | ~d);
            g = (7 * i) % 16;
        }

        f += a + Sines[i] + m[g];
        a = d;
        d = c;
        c = b;
        b += RotateLeft(f, Shifts[i / 16][i % 4]);
    }

    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
}

static std::array<uint32_t, 4> Checksum(const std::vector<uint8_t>& vContainer)
{
    std::array<uint32_t, 4> state{ 0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476 };
    const uint8_t* pData = vContainer.data() + nHashedFrom;
    const size_t nSize = vContainer.size() - nHashedFrom;
    const uint32_t nBits = static_cast<uint32_t>(nSize * 8);
    const uint32_t nBitsTail = (nBits >> 2) | 1;

    const size_t nFull = nSize - nSize % 64;
    for (size_t i = 0; i < nFull; i += 64)
        HashBlock(state, pData + i);

    const size_t nRest = nSize - nFull;
    uint8_t block[64]{};
    if (nRest >= 56)
    {
        std::memcpy(block, pData + nFull, nRest);
        block[nRest] = 0x80;
        HashBlock(state, block);

        std::memset(block, 0, sizeof(block));
        std::memcpy(block, &nBits, 4);
    }
    else
    {
        std::memcpy(block, &nBits, 4);
        std::memcpy(block + 4, pData + nFull, nRest);
        block[4 + nRest] = 0x80;
    }
    std::memcpy(block + 60, &nBitsTail, 4);
    HashBlock(state, block);
    return state;
}

// Operands

static uint32_t Swizzle(const char* sz)
{
    uint32_t n = 0;
    for (uint32_t i = 0; i < 4; i++)
        n |= static_cast<uint32_t>(std::strchr("xyzw", sz[i]) - "xyzw") << (i * 2);
    return n;
}

static Tokens Dst(uint32_t nTemp, const char* szMask)
{
    uint32_t nMask = 0;
    for (const char* p = szMask; *p; p++)
        nMask |= 1u << (std::strchr("xyzw", *p) - "xyzw");
    return { nFourComponents | (nMask << 4) | (nTypeTemp << 12) | nOneIndex, nTemp };
}

static Tokens Src(uint32_t nTemp, const char* szSwizzle)
{
    return { nFourComponents | nSwizzleMode | (Swizzle(szSwizzle) << 4) | (nTypeTemp << 12) | nOneIndex, nTemp };
}

static Tokens Resource(uint32_t nSlot, const char* szSwizzle)
{
    return { nFourComponents | nSwizzleMode | (Swizzle(szSwizzle) << 4) | (nTypeResource << 12) | nOneIndex, nSlot };
}

// One lane of a temp, the form a compare reference takes.
static Tokens Component(uint32_t nTemp, char cLane)
{
    const auto nLane = static_cast<uint32_t>(std::strchr("xyzw", cLane) - "xyzw");
    return { nFourComponents | nSelectMode | (nLane << 4) | (nTypeTemp << 12) | nOneIndex, nTemp };
}

static Tokens ConstantBuffer(uint32_t nSlot, uint32_t nRegister, const char* szSwizzle)
{
    return { nFourComponents | nSwizzleMode | (Swizzle(szSwizzle) << 4) | (nTypeConstantBuffer << 12) | nTwoIndices,
             nSlot, nRegister };
}

static Tokens FilterMode()
{
    return ConstantBuffer(nFilterSlot, 0, "xxxx");
}

static Tokens Modified(Tokens operand, uint32_t nModifier)
{
    operand[0] |= nExtended;
    operand.insert(operand.begin() + 1, nExtendedModifier | (nModifier << 6));
    return operand;
}

static Tokens Negate(Tokens operand)
{
    return Modified(std::move(operand), nModifierNegate);
}

static Tokens Absolute(Tokens operand)
{
    return Modified(std::move(operand), nModifierAbsolute);
}

static uint32_t Bits(float f)
{
    uint32_t n;
    std::memcpy(&n, &f, sizeof(n));
    return n;
}

static Tokens Literal(float x, float y, float z, float w)
{
    return { nFourComponents | (nTypeImmediate << 12), Bits(x), Bits(y), Bits(z), Bits(w) };
}

static Tokens Literal(float x)
{
    return Literal(x, x, x, x);
}

static Tokens Scalar(float x)
{
    return { nOneComponent | (nTypeImmediate << 12), Bits(x) };
}

static void Emit(Tokens& out, uint32_t nOpcode, std::initializer_list<Tokens> operands)
{
    uint32_t nLength = 1;
    for (const auto& operand : operands)
        nLength += static_cast<uint32_t>(operand.size());

    out.push_back(nOpcode | (nLength << 24));
    for (const auto& operand : operands)
        out.insert(out.end(), operand.begin(), operand.end());
}

// Token count of the operand at t[i], 0 for the relative indexing no receiver uses.
static size_t OperandLength(const Tokens& t, size_t i)
{
    const uint32_t nToken = t[i];
    size_t n = (nToken & nExtended) ? 2 : 1;
    if (((nToken >> 12) & 0xFF) == nTypeImmediate)
        return n + ((nToken & 3) == nFourComponents ? 4 : nToken & 3);

    const uint32_t nDimensions = (nToken >> 20) & 3;
    for (uint32_t d = 0; d < nDimensions; d++)
    {
        if (((nToken >> (22 + d * 3)) & 7) != 0)
            return 0;
        n++;
    }
    return n;
}

// The kernel rewrite

// One stock tap, sample_c_lz dst, coord, resource, sampler, ref.
struct Tap
{
    Tokens dst;
    Tokens coord;
    uint32_t nResource;
    Tokens sampler;
    Tokens ref;
    TexelOffset offset;
};

static bool ReadTap(const Tokens& t, size_t i, Tap& tap)
{
    Tokens* operands[5]{ &tap.dst, &tap.coord, nullptr, &tap.sampler, &tap.ref };
    size_t p = i + 2;
    for (size_t n = 0; n < 5; n++)
    {
        const size_t nLength = p < t.size() ? OperandLength(t, p) : 0;
        if (nLength == 0)
            return false;

        if (operands[n])
            operands[n]->assign(t.begin() + p, t.begin() + p + nLength);
        else if (((t[p] >> 12) & 0xFF) == nTypeResource && !(t[p] & nExtended))
            tap.nResource = t[p + 1];
        else
            return false;
        p += nLength;
    }
    return true;
}

static bool IsKernelOffset(uint32_t nExtendedToken, TexelOffset& offset)
{
    if ((nExtendedToken & nExtendedTypeMask) != nExtendedSampleControls || (nExtendedToken & nExtended))
        return false;

    auto Signed4 = [](uint32_t n) { return static_cast<int32_t>(n & 8 ? n - 16 : n); };
    offset = { Signed4((nExtendedToken >> 9) & 0xF), Signed4((nExtendedToken >> 13) & 0xF) };
    for (const auto& stock : StockKernel)
    {
        if (stock.x == offset.x && stock.y == offset.y)
            return true;
    }
    return false;
}

// Scratch temps past the shader's own. a: 2048 tap step in xy, then the sub sample spread in zw. b: tap centre
// in xy, sample in zw. c: samples. blend: weight of the next cascade, then one minus it. next: its uv and depth.
// Also the cascade constants' slot.
struct Scratch
{
    uint32_t a;
    uint32_t b;
    uint32_t c;
    uint32_t blend;
    uint32_t next;
    uint32_t nLightingSlot;
};

static constexpr uint32_t nScratchTemps = 5;

// One tap of the kernel at coord and ref, left in c.x.
static void EmitKernel(Tokens& out, const Tap& tap, const Tokens& coord, const Tokens& ref, const Scratch& r)
{
    const uint32_t a = r.a;
    const uint32_t b = r.b;
    const uint32_t c = r.c;
    const auto shadow = Resource(tap.nResource, "xxxx");

    // Sharp: the kernel centre, which is the tap's own coordinate without its offset.
    Emit(out, nOpLt, { Dst(b, "w"), Literal(0.5f), FilterMode() });
    Emit(out, nOpIf | nIfNonZero, { Src(b, "wwww") });
    Emit(out, nOpSampleCmpLevelZero, { Dst(c, "x"), coord, shadow, tap.sampler, ref });
    Emit(out, nOpElse, {});

    // Cascade size from the atlas: a row of three or the 2x2 grid, so min(height, width / 2).
    Emit(out, nOpResInfo, { Dst(a, "xy"), Scalar(0.0f), Resource(tap.nResource, "xyzw") });
    Emit(out, nOpMul, { Dst(a, "z"), Src(a, "xxxx"), Literal(0.5f) });
    Emit(out, nOpMin, { Dst(a, "z"), Src(a, "zzzz"), Src(a, "yyyy") });
    Emit(out, nOpMul, { Dst(a, "z"), Src(a, "zzzz"), Literal(1.0f / fStockCascade) });
    Emit(out, nOpMax, { Dst(a, "z"), Src(a, "zzzz"), Literal(1.0f) });
    Emit(out, nOpDiv, { Dst(a, "xy"), Src(a, "zzzz"), Src(a, "xyxx") });

    // Spread sqrt((k * k - 1) / 6) texels keeps the stock tap's variance; stored over k to scale the step.
    Emit(out, nOpMad, { Dst(a, "w"), Src(a, "zzzz"), Src(a, "zzzz"), Literal(-1.0f) });
    Emit(out, nOpMul, { Dst(a, "w"), Src(a, "wwww"), Literal(1.0f / 6.0f) });
    Emit(out, nOpSqrt, { Dst(a, "w"), Src(a, "wwww") });
    Emit(out, nOpDiv, { Dst(a, "w"), Src(a, "wwww"), Src(a, "zzzz") });
    Emit(out, nOpMul, { Dst(a, "zw"), Src(a, "xxxy"), Src(a, "wwww") });

    const auto fx = static_cast<float>(tap.offset.x);
    const auto fy = static_cast<float>(tap.offset.y);
    Emit(out, nOpMad, { Dst(b, "xy"), Literal(fx, fy, 0.0f, 0.0f), Src(a, "xyxx"), coord });

    Emit(out, nOpLt, { Dst(b, "z"), Literal(0.0f), Src(a, "wwww") });
    Emit(out, nOpIf | nIfNonZero, { Src(b, "zzzz") });

    static constexpr TexelOffset Corners[]{ { -1, -1 }, { 1, -1 }, { -1, 1 }, { 1, 1 } };
    static constexpr const char* Lanes[]{ "x", "y", "z", "w" };
    for (size_t i = 0; i < 4; i++)
    {
        const auto sx = static_cast<float>(Corners[i].x);
        const auto sy = static_cast<float>(Corners[i].y);
        Emit(out, nOpMad, { Dst(b, "zw"), Src(a, "xxzw"), Literal(0.0f, 0.0f, sx, sy), Src(b, "xxxy") });
        Emit(out, nOpSampleCmpLevelZero, { Dst(c, Lanes[i]), Src(b, "zwzz"), shadow, tap.sampler, ref });
    }
    Emit(out, nOpDp4, { Dst(c, "x"), Src(c, "xyzw"), Literal(0.25f) });

    Emit(out, nOpElse, {});
    Emit(out, nOpSampleCmpLevelZero, { Dst(c, "x"), Src(b, "xyxx"), shadow, tap.sampler, ref });
    Emit(out, nOpEndIf, {});
    Emit(out, nOpEndIf, {});
}

// Once per kernel, from the light space position (next.xy) and depth (next.z) the receiver's own uv and depth came
// from. Selects the cascade the way the receiver does, then weighs how close the pixel sits to that cascade's edge
// and builds the next cascade's uv and depth with the receiver's formula. Slices 0 and 1 are stored relative to
// slice 2, which the receiver always adds.
static void EmitCascadeBlend(Tokens& out, const Scratch& r)
{
    const uint32_t a = r.a;
    const uint32_t b = r.b;
    const uint32_t c = r.c;
    const uint32_t blend = r.blend;
    const uint32_t next = r.next;
    const uint32_t nSlot = r.nLightingSlot;
    auto Lighting = [nSlot](uint32_t nRegister, const char* szSwizzle)
    {
        return ConstantBuffer(nSlot, nRegister, szSwizzle);
    };

    // Distance in the cascade box, then which boxes hold it.
    Emit(out, nOpGe, { Dst(a, "xy"), Src(next, "xyxx"), Literal(0.0f) });
    Emit(out, nOpMovc, { Dst(a, "xy"), Src(a, "xyxx"), Lighting(nCascadeScale, "xyxx"), Lighting(nCascadeScale, "zwzz") });
    Emit(out, nOpMul, { Dst(a, "xy"), Src(a, "xyxx"), Src(next, "xyxx") });
    Emit(out, nOpMax, { Dst(a, "x"), Absolute(Src(a, "xxxx")), Absolute(Src(a, "yyyy")) });
    Emit(out, nOpGe, { Dst(b, "xyz"), Lighting(nCascadeRanges, "yzwy"), Src(a, "xxxx") });

    // Depth inside the first or second cascade's range, then c.x first cascade, c.y second, c.z either.
    Emit(out, nOpLt, { Dst(c, "xz"), Lighting(nCascadeDepthRanges, "xxzz"), Src(next, "zzzz") });
    Emit(out, nOpGe, { Dst(c, "yw"), Lighting(nCascadeDepthRanges, "yyww"), Src(next, "zzzz") });
    Emit(out, nOpAnd, { Dst(c, "xy"), Src(c, "xzxx"), Src(c, "ywyy") });
    Emit(out, nOpAnd, { Dst(c, "xy"), Src(c, "xyxx"), Src(b, "xyxx") });
    Emit(out, nOpOr, { Dst(c, "z"), Src(c, "xxxx"), Src(c, "yyyy") });

    // How far toward the box edge, over the box.
    Emit(out, nOpMovc, { Dst(a, "y"), Src(c, "xxxx"), Lighting(nCascadeRanges, "yyyy"), Lighting(nCascadeRanges, "zzzz") });
    Emit(out, nOpDiv, { Dst(a, "x"), Src(a, "xxxx"), Src(a, "yyyy") });

    // How far toward either end of the depth range, the same way.
    const auto firstRange = Lighting(nCascadeDepthRanges, "xxyy");
    const auto secondRange = Lighting(nCascadeDepthRanges, "zzww");
    Emit(out, nOpMovc, { Dst(a, "yz"), Src(c, "xxxx"), firstRange, secondRange });
    Emit(out, nOpAdd, { Dst(a, "z"), Src(a, "zzzz"), Negate(Src(a, "yyyy")) });
    Emit(out, nOpAdd, { Dst(a, "w"), Src(next, "zzzz"), Negate(Src(a, "yyyy")) });
    Emit(out, nOpDiv, { Dst(a, "w"), Src(a, "wwww"), Src(a, "zzzz") });
    Emit(out, nOpAdd, { Dst(a, "y"), Negate(Src(a, "wwww")), Literal(1.0f) });
    Emit(out, nOpMin, { Dst(a, "w"), Src(a, "wwww"), Src(a, "yyyy") });
    Emit(out, nOpMad, { Dst(a, "w"), Src(a, "wwww"), Literal(-2.0f), Literal(1.0f) });
    Emit(out, nOpMax, { Dst(a, "x"), Src(a, "xxxx"), Src(a, "wwww") });

    const auto bandScale = Literal(1.0f / fBlendBand);
    const auto bandOffset = Literal(1.0f - 1.0f / fBlendBand);
    Emit(out, nOpMad | nSaturate, { Dst(blend, "x"), Src(a, "xxxx"), bandScale, bandOffset });
    Emit(out, nOpAnd, { Dst(blend, "x"), Src(blend, "xxxx"), Src(c, "zzzz") });
    Emit(out, nOpAdd, { Dst(blend, "y"), Negate(Src(blend, "xxxx")), Literal(1.0f) });

    // Next cascade's weights: the second slice when in the first, slice 2 whenever its box holds the pixel.
    Emit(out, nOpAnd, { Dst(a, "y"), Src(c, "xxxx"), Literal(1.0f) });
    Emit(out, nOpAnd, { Dst(a, "z"), Src(b, "zzzz"), Literal(1.0f) });
    Emit(out, nOpMul, { Dst(c, "xyzw"), Src(a, "zzzz"), Lighting(nSliceScaleOffsets + 2, "xyzw") });
    Emit(out, nOpMad, { Dst(c, "xyzw"), Src(a, "yyyy"), Lighting(nSliceScaleOffsets + 1, "xyzw"), Src(c, "xyzw") });
    Emit(out, nOpMad, { Dst(next, "xy"), Src(c, "xyxx"), Src(next, "xyxx"), Src(c, "zwzz") });

    Emit(out, nOpMul, { Dst(a, "w"), Src(a, "zzzz"), Lighting(nSliceDepthScales, "zzzz") });
    Emit(out, nOpMad, { Dst(a, "w"), Src(a, "yyyy"), Lighting(nSliceDepthScales, "yyyy"), Src(a, "wwww") });
    Emit(out, nOpMul, { Dst(a, "x"), Src(a, "zzzz"), Lighting(nSliceDepthOffsets, "zzzz") });
    Emit(out, nOpMad, { Dst(a, "x"), Src(a, "yyyy"), Lighting(nSliceDepthOffsets, "yyyy"), Src(a, "xxxx") });
    Emit(out, nOpMad | nSaturate, { Dst(next, "z"), Src(next, "zzzz"), Src(a, "wwww"), Src(a, "xxxx") });
}

// The kernel tap, faded into the next cascade inside the band.
static void EmitTap(Tokens& out, const Tap& tap, bool bBlend, const Scratch& r)
{
    EmitKernel(out, tap, tap.coord, tap.ref, r);
    if (bBlend)
    {
        Emit(out, nOpLt, { Dst(r.b, "w"), Literal(0.0f), Src(r.blend, "xxxx") });
        Emit(out, nOpIf | nIfNonZero, { Src(r.b, "wwww") });
        Emit(out, nOpMul, { Dst(r.blend, "w"), Src(r.c, "xxxx"), Src(r.blend, "yyyy") });
        EmitKernel(out, tap, Src(r.next, "xyxx"), Component(r.next, 'z'), r);
        Emit(out, nOpMad, { Dst(r.c, "x"), Src(r.c, "xxxx"), Src(r.blend, "xxxx"), Src(r.blend, "wwww") });
        Emit(out, nOpEndIf, {});
    }
    Emit(out, nOpMov, { tap.dst, Src(r.c, "xxxx") });
}

static uint32_t Read32(const std::vector<uint8_t>& v, size_t nOffset)
{
    uint32_t n;
    std::memcpy(&n, v.data() + nOffset, sizeof(n));
    return n;
}

static void Write32(std::vector<uint8_t>& v, size_t nOffset, uint32_t n)
{
    std::memcpy(v.data() + nOffset, &n, sizeof(n));
}

struct Instruction
{
    size_t nAt;
    size_t nLength;
    uint32_t nOpcode;
};

static bool ParseProgram(const Tokens& t, std::vector<Instruction>& program)
{
    for (size_t i = 2; i < t.size();)
    {
        const uint32_t nOpcode = t[i] & nOpcodeMask;
        size_t nLength = (t[i] >> 24) & 0x7F;
        if (nOpcode == nOpCustomData)
            nLength = i + 1 < t.size() ? t[i + 1] : 0;
        if (nLength == 0 || i + nLength > t.size())
            return false;

        program.push_back({ i, nLength, nOpcode });
        i += nLength;
    }
    return true;
}

static bool IsKernelTap(const Tokens& t, const Instruction& in, TexelOffset& offset)
{
    return in.nOpcode == nOpSampleCmpLevelZero && (t[in.nAt] & nExtended) && IsKernelOffset(t[in.nAt + 1], offset);
}

// break, breakc, call, callc, case, continue, continuec, default, else, endif, endloop, endswitch, if, loop, ret,
// retc, switch.
static bool IsFlowControl(uint32_t nOpcode)
{
    switch (nOpcode)
    {
    case 2: case 3: case 4: case 5: case 6: case 7: case 8: case 10: case 18: case 21: case 22: case 23: case 31:
    case 48: case 62: case 63: case 76:
        return true;
    default:
        return false;
    }
}

// Component a source operand reads for lane n.
static uint32_t Lane(const Tokens& operand, uint32_t n)
{
    const uint32_t nMode = (operand[0] >> 2) & 3;
    if (nMode == nSwizzleMode >> 2)
        return (operand[0] >> (4 + n * 2)) & 3;
    if (nMode == nSelectMode >> 2)
        return (operand[0] >> 4) & 3;
    return n;
}

static Tokens Reswizzled(Tokens operand, uint32_t x, uint32_t y)
{
    const uint32_t nSwizzle = x | (y << 2) | (y << 4) | (y << 6);
    operand[0] = (operand[0] & ~0xFFCu) | nSwizzleMode | (nSwizzle << 4);
    return operand;
}

static bool IsTemp(const Tokens& operand)
{
    return ((operand[0] >> 12) & 0xFF) == nTypeTemp && (operand[0] & 3) == nFourComponents;
}

static uint32_t TempIndex(const Tokens& operand)
{
    return operand[(operand[0] & nExtended) ? 2 : 1];
}

// The operands of one instruction, past its opcode tokens. Empty when one uses relative indexing.
static std::vector<Tokens> Operands(const Tokens& t, const Instruction& in)
{
    size_t p = in.nAt + 1;
    if (t[in.nAt] & nExtended)
    {
        while (t[p] & nExtended)
            p++;
        p++;
    }

    std::vector<Tokens> operands;
    while (p < in.nAt + in.nLength)
    {
        const size_t nLength = OperandLength(t, p);
        if (nLength == 0)
            return {};
        operands.emplace_back(t.begin() + p, t.begin() + p + nLength);
        p += nLength;
    }
    return operands;
}

// The mad that last wrote the lanes of a temp, with nothing branching between. -1 when there is none.
static ptrdiff_t FindWriter(const Tokens& t, const std::vector<Instruction>& program, size_t nTap, size_t nFloor,
                            const Tokens& operand, uint32_t nLanes)
{
    if (!IsTemp(operand))
        return -1;

    for (size_t k = nTap; k-- > nFloor;)
    {
        const auto& in = program[k];
        if (IsFlowControl(in.nOpcode) || in.nOpcode >= nOpDclConstantBuffer)
            return -1;

        const auto operands = Operands(t, in);
        if (operands.empty())
            continue;

        const auto& dst = operands[0];
        const bool bMaskMode = ((dst[0] >> 2) & 3) == 0;
        if (!IsTemp(dst) || !bMaskMode || TempIndex(dst) != TempIndex(operand))
            continue;

        const uint32_t nMask = (dst[0] >> 4) & 0xF;
        if ((nMask & nLanes) == 0)
            continue;

        const bool bWhole = (nMask & nLanes) == nLanes;
        return bWhole && in.nOpcode == nOpMad && operands.size() == 4 ? static_cast<ptrdiff_t>(k) : -1;
    }
    return -1;
}

// A source copied into the scratch just ahead of the instruction that reads it.
struct ScratchCopy
{
    size_t nInstruction;
    Tokens dst;
    Tokens src;
};

// Each sun kernel's uv comes from mad(scale, position, offset) and its depth from mad(depth, scale, offset).
// The light space position and depth are copied out there, before the uv overwrites them.
static bool FindCascadeInputs(const Tokens& t, const std::vector<Instruction>& program, size_t nFirstTap,
                              size_t nFloor, uint32_t next, std::vector<ScratchCopy>& copies)
{
    Tap tap;
    if (!ReadTap(t, program[nFirstTap].nAt, tap))
        return false;

    const uint32_t u = Lane(tap.coord, 0);
    const uint32_t v = Lane(tap.coord, 1);
    const uint32_t d = Lane(tap.ref, 0);
    const auto nUv = FindWriter(t, program, nFirstTap, nFloor, tap.coord, (1u << u) | (1u << v));
    const auto nDepth = FindWriter(t, program, nFirstTap, nFloor, tap.ref, 1u << d);
    if (nUv < 0 || nDepth < 0)
        return false;

    const auto position = Operands(t, program[nUv])[2];
    const auto depth = Operands(t, program[nDepth])[1];
    if ((position[0] & 3) != nFourComponents || (depth[0] & 3) != nFourComponents)
        return false;

    const auto x = Lane(position, u);
    const auto y = Lane(position, v);
    const auto z = Lane(depth, d);
    copies.push_back({ static_cast<size_t>(nUv), Dst(next, "xy"), Reswizzled(position, x, y) });
    copies.push_back({ static_cast<size_t>(nDepth), Dst(next, "z"), Reswizzled(depth, z, z) });
    return true;
}

// Rewrites the shader program's kernel taps. False leaves the shader as the game made it.
static bool RewriteProgram(const Tokens& t, uint32_t nLightingSlot, Tokens& out)
{
    std::vector<Instruction> program;
    if (!ParseProgram(t, program))
        return false;

    size_t nTemps = 0;
    bool bCascades = false;
    std::vector<size_t> taps;
    for (size_t k = 0; k < program.size(); k++)
    {
        const auto& in = program[k];
        TexelOffset offset;
        if (in.nOpcode == nOpDclConstantBuffer && t[in.nAt + 2] == nFilterSlot)
            return false;

        // Sun receivers declare the lighting buffer up to the cascade registers; spot receivers stop short.
        if (in.nOpcode == nOpDclConstantBuffer && in.nLength > 3 && t[in.nAt + 2] == nLightingSlot)
            bCascades = t[in.nAt + 3] >= nLightingRegisters;
        if (in.nOpcode == nOpDclTemps)
            nTemps = t[in.nAt + 1];
        if (nTemps != 0 && IsKernelTap(t, in, offset))
            taps.push_back(k);
    }
    if (taps.empty())
        return false;

    const uint32_t nFree = static_cast<uint32_t>(nTemps);
    const Scratch r{ nFree, nFree + 1, nFree + 2, nFree + 3, nFree + 4, nLightingSlot };

    // Kernels whose position and depth were found fade into the next cascade; tap k of the list belongs to
    // kernel k / 8.
    const size_t nKernelTaps = std::size(StockKernel);
    std::vector<ScratchCopy> copies;
    std::vector<bool> blended(taps.size() / nKernelTaps + 1, false);
    for (size_t g = 0; bCascades && g + nKernelTaps <= taps.size(); g += nKernelTaps)
    {
        const size_t nFloor = g == 0 ? 0 : taps[g - 1] + 1;
        blended[g / nKernelTaps] = FindCascadeInputs(t, program, taps[g], nFloor, r.next, copies);
    }

    out.assign(t.begin(), t.begin() + 2);
    size_t nTap = 0;
    for (size_t k = 0; k < program.size(); k++)
    {
        const auto& in = program[k];
        for (const auto& copy : copies)
        {
            if (copy.nInstruction == k)
                Emit(out, nOpMov, { copy.dst, copy.src });
        }

        // The filter mode buffer is declared with the others, ahead of the temps.
        if (in.nOpcode == nOpDclTemps)
        {
            const uint32_t nOperand = nFourComponents | nSwizzleMode | (Swizzle("xyzw") << 4)
                | (nTypeConstantBuffer << 12) | nTwoIndices;
            Emit(out, nOpDclConstantBuffer, { { nOperand, nFilterSlot, 1 } });
            Emit(out, nOpDclTemps, { { nFree + nScratchTemps } });
            continue;
        }

        if (nTap == taps.size() || taps[nTap] != k)
        {
            out.insert(out.end(), t.begin() + in.nAt, t.begin() + in.nAt + in.nLength);
            continue;
        }

        Tap tap;
        if (!ReadTap(t, in.nAt, tap) || !IsKernelOffset(t[in.nAt + 1], tap.offset))
            return false;

        const bool bBlend = blended[nTap / nKernelTaps];
        if (bBlend && nTap % nKernelTaps == 0)
            EmitCascadeBlend(out, r);
        EmitTap(out, tap, bBlend, r);
        nTap++;
    }

    out[1] = static_cast<uint32_t>(out.size());
    return true;
}

// The lighting buffer's slot from the reflection chunk, none when the shader carries no reflection.
static uint32_t FindLightingSlot(const std::vector<uint8_t>& v)
{
    const uint32_t nChunks = Read32(v, nChunkCountOffset);
    for (uint32_t c = 0; c < nChunks; c++)
    {
        const uint32_t nChunk = Read32(v, nChunkTableOffset + c * 4);
        if (nChunk + 8 + nRdefResourceTable + 4 > v.size() || std::memcmp(v.data() + nChunk, "RDEF", 4) != 0)
            continue;

        const size_t nData = nChunk + 8;
        const size_t nEnd = nData + Read32(v, nChunk + 4);
        const uint32_t nBindings = Read32(v, nData + nRdefResourceCount);
        const size_t nTable = nData + Read32(v, nData + nRdefResourceTable);
        for (uint32_t b = 0; b < nBindings; b++)
        {
            const size_t nBinding = nTable + b * nRdefBindingSize;
            if (nBinding + nRdefBindingSize > nEnd)
                return nNoSlot;

            const size_t nName = nData + Read32(v, nBinding);
            const bool bNameFits = nName + sizeof(szLightingBuffer) <= nEnd;
            if (!bNameFits || Read32(v, nBinding + nRdefBindingType) != nBindingConstantBuffer)
                continue;
            if (std::memcmp(v.data() + nName, szLightingBuffer, sizeof(szLightingBuffer)) == 0)
                return Read32(v, nBinding + nRdefBindingSlot);
        }
    }
    return nNoSlot;
}

static bool RewriteKernel(const void* pCode, size_t nSize, std::vector<uint8_t>& vOut)
{
    const auto* pBytes = static_cast<const uint8_t*>(pCode);
    if (!pCode || nSize < nChunkTableOffset || std::memcmp(pBytes, "DXBC", 4) != 0)
        return false;

    std::vector<uint8_t> vIn(pBytes, pBytes + nSize);
    const auto hash = Checksum(vIn);
    if (std::memcmp(hash.data(), vIn.data() + nChecksumOffset, sizeof(hash)) != 0)
        return false;

    const uint32_t nChunks = Read32(vIn, nChunkCountOffset);
    if (nChunkTableOffset + nChunks * 4 > nSize)
        return false;

    for (uint32_t c = 0; c < nChunks; c++)
    {
        const uint32_t nChunk = Read32(vIn, nChunkTableOffset + c * 4);
        if (nChunk + 8 > nSize || std::memcmp(vIn.data() + nChunk, "SHDR", 4) != 0)
            continue;

        const uint32_t nBytes = Read32(vIn, nChunk + 4);
        if (nChunk + 8 + nBytes > nSize)
            return false;

        Tokens program(nBytes / 4);
        std::memcpy(program.data(), vIn.data() + nChunk + 8, program.size() * 4);

        Tokens rewritten;
        if (!RewriteProgram(program, FindLightingSlot(vIn), rewritten))
            return false;

        const auto nNewBytes = static_cast<uint32_t>(rewritten.size() * 4);
        const uint32_t nGrowth = nNewBytes - nBytes;

        vOut.assign(vIn.begin(), vIn.begin() + nChunk + 8);
        vOut.resize(vOut.size() + nNewBytes);
        std::memcpy(vOut.data() + nChunk + 8, rewritten.data(), nNewBytes);
        vOut.insert(vOut.end(), vIn.begin() + nChunk + 8 + nBytes, vIn.end());

        Write32(vOut, nChunk + 4, nNewBytes);
        for (uint32_t other = 0; other < nChunks; other++)
        {
            const uint32_t nOffset = Read32(vOut, nChunkTableOffset + other * 4);
            if (nOffset > nChunk)
                Write32(vOut, nChunkTableOffset + other * 4, nOffset + nGrowth);
        }
        Write32(vOut, nTotalSizeOffset, static_cast<uint32_t>(vOut.size()));

        const auto newHash = Checksum(vOut);
        std::memcpy(vOut.data() + nChecksumOffset, newHash.data(), sizeof(newHash));
        return true;
    }
    return false;
}

// Direct3D 10 hooks

// CD3D10Renderer, device at +38h.
static constexpr uintptr_t nRendererDevice = 0x38;

// ID3D10Device vtable slot.
static constexpr size_t nCreatePixelShaderSlot = 82;

static SafetyHookMid DeviceCreatedHook{};
static SafetyHookInline CreatePixelShaderHook{};

static HRESULT STDMETHODCALLTYPE CreatePixelShader(ID3D10Device* pDevice, const void* pCode, SIZE_T nSize,
                                                  ID3D10PixelShader** ppShader)
{
    std::vector<uint8_t> vPatched;
    if (RewriteKernel(pCode, nSize, vPatched))
    {
        const auto hr = CreatePixelShaderHook.stdcall<HRESULT>(pDevice, vPatched.data(), vPatched.size(), ppShader);
        if (SUCCEEDED(hr))
            return hr;
    }
    return CreatePixelShaderHook.stdcall<HRESULT>(pDevice, pCode, nSize, ppShader);
}

static ID3D10Buffer* pFilterBuffer = nullptr;
static int32_t nBufferedFilter = -1;

// Bound every frame; an unbound slot reads zero, which is soft.
static void UpdateFilterBuffer(ID3D10Device* pDevice)
{
    if (pFilterBuffer == nullptr)
    {
        const D3D10_BUFFER_DESC desc{ 16, D3D10_USAGE_DEFAULT, D3D10_BIND_CONSTANT_BUFFER, 0, 0 };
        if (FAILED(pDevice->CreateBuffer(&desc, nullptr, &pFilterBuffer)))
            return;
    }

    const int32_t nFilter = nShadowFiltering.load(std::memory_order_relaxed);
    if (nFilter != nBufferedFilter)
    {
        const float Mode[4]{ nFilter == nFilterSharp ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f };
        pDevice->UpdateSubresource(pFilterBuffer, 0, nullptr, Mode, 0, 0);
        nBufferedFilter = nFilter;
    }
    pDevice->PSSetConstantBuffers(nFilterSlot, 1, &pFilterBuffer);
}

// FUN_10421620, past every device creation path. EDI = renderer.
static void DeviceCreated(SafetyHookContext& regs)
{
    static bool bHooked = false;
    auto* pDevice = *reinterpret_cast<ID3D10Device**>(regs.edi + nRendererDevice);
    if (bHooked || pDevice == nullptr)
        return;

    auto** ppVTable = *reinterpret_cast<void***>(pDevice);
    CreatePixelShaderHook = safetyhook::create_inline(ppVTable[nCreatePixelShaderSlot], CreatePixelShader);
    bHooked = true;
}

// Direct3D 9

namespace dx9
{

// SM3 opcodes.
static constexpr uint32_t nOpMov = 1;
static constexpr uint32_t nOpAdd = 2;
static constexpr uint32_t nOpMad = 4;
static constexpr uint32_t nOpMul = 5;
static constexpr uint32_t nOpDp3 = 8;
static constexpr uint32_t nOpMin = 10;
static constexpr uint32_t nOpDcl = 31;
static constexpr uint32_t nOpDefb = 47;
static constexpr uint32_t nOpDefi = 48;
static constexpr uint32_t nOpDef = 81;
static constexpr uint32_t nOpTexld = 66;
static constexpr uint32_t nOpTexldl = 95;
static constexpr uint32_t nOpIfc = 41;
static constexpr uint32_t nOpElse = 42;
static constexpr uint32_t nOpEndIf = 43;
static constexpr uint32_t nOpComment = 0xFFFE;
static constexpr uint32_t nOpEnd = 0xFFFF;

// Instruction token: opcode in bits 0..15, controls in 16..23, parameter count in 24..27.
static constexpr uint32_t nIfGreater = 1u << 16;
static constexpr uint32_t nPredicated = 1u << 28;
static constexpr uint32_t nPixelShader30 = 0xFFFF0300;

// Parameter token: number in bits 0..10, type in 28..30 plus 11..12, relative flag at 13.
static constexpr uint32_t nTypeTemp = 0;
static constexpr uint32_t nTypeConst = 2;
static constexpr uint32_t nTypeSampler = 10;
static constexpr uint32_t nRelative = 1u << 13;
static constexpr uint32_t nIdentity = 0xE4;
static constexpr uint32_t nModNegate = 1;
static constexpr uint32_t nSaturate = 1u << 20;
static constexpr uint32_t nMaxTemps = 32;

// Constants the rewritten receivers read, above anything the game uses. One constant register per instruction.
static constexpr uint32_t nBlendConst = 220;  // 1, 3, -2 / band, 0
static constexpr uint32_t nModeConst = 221;   // sharp, 0, 0, 0
static constexpr uint32_t nCornerConst = 222; // spread x, -spread y, 0.25, 0
static constexpr uint32_t nSpreadConst = 223; // spread x, spread y, k, 1

struct Instruction
{
    size_t nAt;
    uint32_t nOpcode;
    size_t nParams;
};

// The eight taps of one stock kernel and the register their offsets are added to.
struct Kernel
{
    size_t Taps[8];
    size_t nFirstWriter;
    uint32_t nBase;
};

static uint32_t TypeOf(uint32_t nParam)
{
    return ((nParam >> 28) & 7) | ((nParam >> 8) & 0x18);
}

static uint32_t TypeBits(uint32_t nType)
{
    return ((nType & 7) << 28) | ((nType & 0x18) << 8);
}

static uint32_t Mask(const char* sz)
{
    uint32_t n = 0;
    for (const char* p = sz; *p; p++)
        n |= 1u << (std::strchr("xyzw", *p) - "xyzw");
    return n;
}

static uint32_t Dst(uint32_t nType, uint32_t nRegister, const char* szMask)
{
    return 0x80000000 | TypeBits(nType) | nRegister | (Mask(szMask) << 16);
}

static uint32_t Src(uint32_t nType, uint32_t nRegister, uint32_t nSwizzle = nIdentity, uint32_t nModifier = 0)
{
    return 0x80000000 | TypeBits(nType) | nRegister | (nSwizzle << 16) | (nModifier << 24);
}

static uint32_t Temp(uint32_t nRegister, const char* szSwizzle, uint32_t nModifier = 0)
{
    return Src(nTypeTemp, nRegister, Swizzle(szSwizzle), nModifier);
}

static uint32_t Const(uint32_t nRegister, const char* szSwizzle, uint32_t nModifier = 0)
{
    return Src(nTypeConst, nRegister, Swizzle(szSwizzle), nModifier);
}

static void Emit(Tokens& out, uint32_t nOpcode, std::initializer_list<uint32_t> params)
{
    out.push_back(nOpcode | (static_cast<uint32_t>(params.size()) << 24));
    out.insert(out.end(), params.begin(), params.end());
}

// nop, call through label, rep through breakc, texkill and breakp write nothing; declarations are skipped.
static bool HasDestination(uint32_t nOpcode)
{
    switch (nOpcode)
    {
    case 0: case 25: case 26: case 27: case 28: case 29: case 30: case 38: case 39: case 40:
    case nOpIfc: case nOpElse: case nOpEndIf: case 44: case 45: case 65: case 96:
    case nOpDcl: case nOpDefb: case nOpDefi: case nOpDef:
        return false;
    default:
        return true;
    }
}

// call through label, rep through breakc, breakp.
static bool IsFlowControl(uint32_t nOpcode)
{
    return (nOpcode >= 25 && nOpcode <= 30) || (nOpcode >= 38 && nOpcode <= 45) || nOpcode == 96;
}

static bool Parse(const Tokens& t, std::vector<Instruction>& program)
{
    for (size_t i = 1; i < t.size();)
    {
        const uint32_t nOpcode = t[i] & 0xFFFF;
        if (nOpcode == nOpEnd)
            return true;

        size_t nParams = (t[i] >> 24) & 0xF;
        if (nOpcode == nOpComment)
            nParams = (t[i] >> 16) & 0x7FFF;
        else
            program.push_back({ i, nOpcode, nParams });
        i += 1 + nParams;
    }
    return false;
}

// Temp writes and every temp or constant read, as the patch needs them.
struct Usage
{
    uint32_t nTemps = 0;
    bool bSafe = true;
};

static Usage ScanUsage(const Tokens& t, const std::vector<Instruction>& program)
{
    Usage usage;
    for (const auto& in : program)
    {
        if (in.nOpcode == nOpDcl || in.nOpcode == nOpDef || in.nOpcode == nOpDefi || in.nOpcode == nOpDefb)
        {
            const uint32_t nParam = t[in.nAt + (in.nOpcode == nOpDcl ? 2 : 1)];
            if (TypeOf(nParam) == nTypeConst && (nParam & 0x7FF) >= nBlendConst)
                usage.bSafe = false;
            continue;
        }
        for (size_t p = 1; p <= in.nParams; p++)
        {
            const uint32_t nParam = t[in.nAt + p];
            if (nParam & nRelative)
                usage.bSafe = false;
            if (TypeOf(nParam) == nTypeTemp)
                usage.nTemps = (std::max)(usage.nTemps, (nParam & 0x7FF) + 1);
            if (TypeOf(nParam) == nTypeConst && (nParam & 0x7FF) >= nBlendConst)
                usage.bSafe = false;
        }
    }
    return usage;
}

static bool WritesTemp(const Tokens& t, const Instruction& in, uint32_t nRegister)
{
    if (!HasDestination(in.nOpcode) || in.nParams == 0)
        return false;
    const uint32_t nDst = t[in.nAt + 1];
    return TypeOf(nDst) == nTypeTemp && (nDst & 0x7FF) == nRegister;
}

static bool IsPlainTemp(uint32_t nParam)
{
    return TypeOf(nParam) == nTypeTemp && ((nParam >> 16) & 0xFF) == nIdentity && ((nParam >> 24) & 0xF) == 0
        && !(nParam & nRelative);
}

// Each tap's coordinate comes from an add or mad onto one shared register that holds still until the last tap.
static bool FindKernel(const Tokens& t, const std::vector<Instruction>& program, const size_t* pTaps,
                       Kernel& kernel)
{
    uint32_t nCandidates = 0;
    size_t Writers[8];
    for (size_t i = 0; i < 8; i++)
    {
        const auto& tap = program[pTaps[i]];
        const uint32_t nCoord = t[tap.nAt + 2];
        if ((t[tap.nAt] & nPredicated) || !IsPlainTemp(nCoord))
            return false;

        size_t w = pTaps[i];
        while (w > 0 && !WritesTemp(t, program[--w], nCoord & 0x7FF)) {}
        const auto& writer = program[w];
        if (!WritesTemp(t, writer, nCoord & 0x7FF) || (writer.nOpcode != nOpAdd && writer.nOpcode != nOpMad))
            return false;

        uint32_t nSources = 0;
        for (size_t p = 2; p <= writer.nParams; p++)
        {
            const uint32_t nParam = t[writer.nAt + p];
            if (IsPlainTemp(nParam) && (nParam & 0x7FF) < 32)
                nSources |= 1u << (nParam & 0x7FF);
        }
        nCandidates = i == 0 ? nSources : nCandidates & nSources;
        Writers[i] = w;
    }

    if (nCandidates == 0 || (nCandidates & (nCandidates - 1)) != 0)
        return false;

    kernel.nBase = 0;
    while (!(nCandidates & (1u << kernel.nBase)))
        kernel.nBase++;

    kernel.nFirstWriter = *std::min_element(Writers, Writers + 8);
    const size_t nLastWriter = *std::max_element(Writers, Writers + 8);
    const size_t nLastTap = *std::max_element(pTaps, pTaps + 8);
    // The last writer may move the base in place; nothing before it may.
    for (size_t i = kernel.nFirstWriter; i <= nLastTap; i++)
    {
        if (IsFlowControl(program[i].nOpcode))
            return false;
        if (i < nLastWriter && WritesTemp(t, program[i], kernel.nBase))
            return false;
    }

    std::copy(pTaps, pTaps + 8, kernel.Taps);
    return true;
}

static std::vector<Kernel> FindKernels(const Tokens& t, const std::vector<Instruction>& program)
{
    std::vector<Kernel> kernels;
    for (uint32_t nSampler = 0; nSampler < 16; nSampler++)
    {
        std::vector<size_t> taps;
        for (size_t i = 0; i < program.size(); i++)
        {
            const uint32_t nParam = program[i].nParams == 3 ? t[program[i].nAt + 3] : 0;
            if (program[i].nOpcode == nOpTexld && TypeOf(nParam) == nTypeSampler && (nParam & 0x7FF) == nSampler)
                taps.push_back(i);
        }
        if (taps.empty() || taps.size() % 8 != 0)
            continue;

        for (size_t b = 0; b < taps.size(); b += 8)
        {
            Kernel kernel;
            if (FindKernel(t, program, taps.data() + b, kernel))
                kernels.push_back(kernel);
        }
    }

    // Kernels that interleave would share the scratch registers.
    auto Earlier = [](const Kernel& a, const Kernel& b) { return a.nFirstWriter < b.nFirstWriter; };
    std::sort(kernels.begin(), kernels.end(), Earlier);
    for (size_t k = 1; k < kernels.size(); k++)
    {
        if (kernels[k].nFirstWriter <= *std::max_element(kernels[k - 1].Taps, kernels[k - 1].Taps + 8))
            return {};
    }
    return kernels;
}

// Scratch temps past the game's own: base copy, centre, sample coordinate, sample, sum. Then for the cascade
// blend: next cascade's base, weights (the receiver's, then the blend's), first result, next tap coordinate.
struct Scratch
{
    uint32_t b;
    uint32_t p;
    uint32_t q;
    uint32_t s;
    uint32_t a;
    uint32_t n;
    uint32_t w;
    uint32_t e;
    uint32_t m;
};

static constexpr uint32_t nScratchTemps = 9;

// Where a sun kernel's inputs come from: the receiver's light space position and depth, its cascade weights and
// the constant registers it builds the slices from. Weights are nested, lane i set for cascade i and every larger
// one, so the next cascade's weights are the current ones with their first set lane cleared.
struct CascadeInputs
{
    size_t nPositionAt;
    uint32_t nPosition;
    size_t nDepthAt;
    uint32_t nDepth;
    size_t nWeightsAt;
    uint32_t nWeights;
    uint32_t nSecondSlice;
    uint32_t nThirdSlice;
    uint32_t nDepthScales;
    uint32_t nDepthOffsets;
    bool bSaturated;
};

static uint32_t SrcLane(uint32_t nParam, uint32_t nLane)
{
    return (nParam >> (16 + nLane * 2)) & 3;
}

static uint32_t WithSwizzle(uint32_t nParam, uint32_t x, uint32_t y)
{
    const uint32_t nSwizzle = x | (y << 2) | (y << 4) | (y << 6);
    return (nParam & ~(0xFFu << 16)) | (nSwizzle << 16);
}

// The instruction that last wrote any of the lanes, with nothing branching between. -1 when there is none.
static ptrdiff_t FindWriter(const Tokens& t, const std::vector<Instruction>& program, size_t nBefore, size_t nFloor,
                            uint32_t nRegister, uint32_t nLanes)
{
    for (size_t k = nBefore; k-- > nFloor;)
    {
        const auto& in = program[k];
        if (IsFlowControl(in.nOpcode))
            return -1;
        if (WritesTemp(t, in, nRegister) && ((t[in.nAt + 1] >> 16) & nLanes) != 0)
            return static_cast<ptrdiff_t>(k);
    }
    return -1;
}

static bool IsPlainSource(uint32_t nParam)
{
    return ((nParam >> 24) & 0xF) == 0 && !(nParam & nRelative);
}

// The slices come from mul s, w.y, c; mad s, w.x, c, s; mad s, w.z, c, s in any order.
static bool FindSlices(const Tokens& t, const std::vector<Instruction>& program, size_t nUv, size_t nFloor,
                       uint32_t nSlice, CascadeInputs& inputs)
{
    uint32_t Slices[3]{};
    ptrdiff_t k = static_cast<ptrdiff_t>(nUv);
    for (int i = 0; i < 3; i++)
    {
        k = FindWriter(t, program, static_cast<size_t>(k), nFloor, nSlice, 0xF);
        if (k < 0)
            return false;

        const auto& in = program[k];
        const uint32_t nWeight = t[in.nAt + 2];
        const uint32_t nConst = t[in.nAt + 3];
        const uint32_t nLane = SrcLane(nWeight, 0);
        const bool bShape = (in.nOpcode == nOpMul && in.nParams == 3) || (in.nOpcode == nOpMad && in.nParams == 4);
        if (!bShape || TypeOf(nWeight) != nTypeTemp || (nWeight & 0x7FF) != inputs.nWeights || nLane > 2)
            return false;
        if (TypeOf(nConst) != nTypeConst || !IsPlainSource(nConst))
            return false;
        Slices[nLane] = (nConst & 0x7FF) + 1;
        if (in.nOpcode == nOpMul)
            break;
    }
    if (Slices[1] == 0 || Slices[2] == 0)
        return false;

    inputs.nSecondSlice = Slices[1] - 1;
    inputs.nThirdSlice = Slices[2] - 1;
    return true;
}

// dp3 d, w, c. Gives the weights register and the constant.
static bool ReadWeightedConst(const Tokens& t, const Instruction& in, uint32_t& nWeights, uint32_t& nConst)
{
    if (in.nOpcode != nOpDp3 || in.nParams != 3)
        return false;

    const uint32_t nWeight = t[in.nAt + 2];
    const uint32_t nSource = t[in.nAt + 3];
    if (TypeOf(nWeight) != nTypeTemp || !IsPlainSource(nWeight) || TypeOf(nSource) != nTypeConst)
        return false;

    nWeights = nWeight & 0x7FF;
    nConst = nSource & 0x7FF;
    return true;
}

// The kernel base is mad b, b, (1,1,1,0), (0,0,0,1) over uv from mad b.xy, s, position, s.zw and depth from
// mad d, depth, dp3(w, scales), dp3(w, offsets).
static bool FindCascadeInputs(const Tokens& t, const std::vector<Instruction>& program, const Kernel& kernel,
                              size_t nFloor, CascadeInputs& inputs)
{
    const uint32_t nBase = kernel.nBase;
    auto PastBaseFill = [&](uint32_t nLanes)
    {
        auto k = FindWriter(t, program, kernel.nFirstWriter, nFloor, nBase, nLanes);
        const bool bFill = k >= 0 && program[k].nOpcode == nOpMad && (t[program[k].nAt + 2] & 0x7FF) == nBase
            && TypeOf(t[program[k].nAt + 2]) == nTypeTemp;
        return bFill ? FindWriter(t, program, static_cast<size_t>(k), nFloor, nBase, nLanes) : k;
    };

    const auto nUv = PastBaseFill(3);
    if (nUv < 0 || program[nUv].nOpcode != nOpMad || program[nUv].nParams != 4)
        return false;

    const auto& uv = program[nUv];
    const uint32_t nScale = t[uv.nAt + 2];
    const uint32_t nPosition = t[uv.nAt + 3];
    const uint32_t nOffset = t[uv.nAt + 4];
    const bool bSlice = TypeOf(nScale) == nTypeTemp && TypeOf(nOffset) == nTypeTemp
        && (nScale & 0x7FF) == (nOffset & 0x7FF);
    if (((t[uv.nAt + 1] >> 16) & 3) != 3 || !bSlice || !IsPlainSource(nPosition))
        return false;
    inputs.nPositionAt = static_cast<size_t>(nUv);
    inputs.nPosition = WithSwizzle(nPosition, SrcLane(nPosition, 0), SrcLane(nPosition, 1));

    // Depth: mov b.zw, d, then d from its mad.
    const auto nMove = PastBaseFill(4);
    if (nMove < 0 || program[nMove].nOpcode != nOpMov || TypeOf(t[program[nMove].nAt + 2]) != nTypeTemp)
        return false;
    const uint32_t nRef = t[program[nMove].nAt + 2];
    const uint32_t nRefLane = SrcLane(nRef, 2);
    const auto nRefWriter = FindWriter(t, program, static_cast<size_t>(nMove), nFloor, nRef & 0x7FF, 1u << nRefLane);
    if (nRefWriter < 0 || program[nRefWriter].nOpcode != nOpMad || program[nRefWriter].nParams != 4)
        return false;

    const auto& ref = program[nRefWriter];
    const uint32_t nDepth = t[ref.nAt + 2];
    const uint32_t nScales = t[ref.nAt + 3];
    const uint32_t nOffsets = t[ref.nAt + 4];
    if (!IsPlainSource(nDepth) || TypeOf(nScales) != nTypeTemp || TypeOf(nOffsets) != nTypeTemp)
        return false;
    inputs.nDepthAt = static_cast<size_t>(nRefWriter);
    inputs.nDepth = WithSwizzle(nDepth, SrcLane(nDepth, nRefLane), SrcLane(nDepth, nRefLane));
    inputs.bSaturated = (t[ref.nAt + 1] & nSaturate) != 0;

    const uint32_t nScaleLane = SrcLane(nScales, nRefLane);
    const uint32_t nOffsetLane = SrcLane(nOffsets, nRefLane);
    const auto nScaleAt = FindWriter(t, program, static_cast<size_t>(nRefWriter), nFloor, nScales & 0x7FF,
                                     1u << nScaleLane);
    const auto nOffsetAt = FindWriter(t, program, static_cast<size_t>(nRefWriter), nFloor, nOffsets & 0x7FF,
                                      1u << nOffsetLane);
    if (nScaleAt < 0 || nOffsetAt < 0)
        return false;

    uint32_t nOffsetWeights = 0;
    if (!ReadWeightedConst(t, program[nScaleAt], inputs.nWeights, inputs.nDepthScales)
        || !ReadWeightedConst(t, program[nOffsetAt], nOffsetWeights, inputs.nDepthOffsets)
        || nOffsetWeights != inputs.nWeights)
        return false;
    inputs.nWeightsAt = static_cast<size_t>((std::min)(nScaleAt, nOffsetAt));

    return FindSlices(t, program, static_cast<size_t>(nUv), nFloor, nScale & 0x7FF, inputs);
}

// Once per kernel, past the base copy: the next cascade's base into n and the blend weight into w.xy. The local
// cascade coordinates are the row tile (3u - cascade, v) and the depth, which spans the cascade's depth range.
static void EmitCascadeBlend(Tokens& out, const CascadeInputs& inputs, const Scratch& r)
{
    const uint32_t nOne = Const(nBlendConst, "xxxx");
    const uint32_t nZero = Const(nBlendConst, "wwww");

    Emit(out, nOpMov, { Dst(nTypeTemp, r.q, "xyzw"), nZero });
    Emit(out, nOpMul, { Dst(nTypeTemp, r.q, "y"), Temp(r.w, "xxxx"), Temp(r.w, "yyyy") });
    Emit(out, nOpMov, { Dst(nTypeTemp, r.q, "z"), Temp(r.w, "zzzz") });
    Emit(out, nOpMul, { Dst(nTypeTemp, r.p, "xyzw"), Temp(r.q, "zzzz"), Const(inputs.nThirdSlice, "xyzw") });
    Emit(out, nOpMad, { Dst(nTypeTemp, r.p, "xyzw"), Temp(r.q, "yyyy"), Const(inputs.nSecondSlice, "xyzw"),
                        Temp(r.p, "xyzw") });
    Emit(out, nOpMad, { Dst(nTypeTemp, r.s, "xy"), Temp(r.p, "xyzw"), Temp(r.n, "xyzw"), Temp(r.p, "zwzw") });
    Emit(out, nOpDp3, { Dst(nTypeTemp, r.p, "x"), Temp(r.q, "xyzw"), Const(inputs.nDepthScales, "xyzw") });
    Emit(out, nOpDp3, { Dst(nTypeTemp, r.p, "y"), Temp(r.q, "xyzw"), Const(inputs.nDepthOffsets, "xyzw") });
    const uint32_t nDepthDst = Dst(nTypeTemp, r.s, "z") | (inputs.bSaturated ? nSaturate : 0);
    Emit(out, nOpMad, { nDepthDst, Temp(r.n, "zzzz"), Temp(r.p, "xxxx"), Temp(r.p, "yyyy") });

    // Distance to the nearest edge of the cascade, by tile and by depth range.
    Emit(out, nOpAdd, { Dst(nTypeTemp, r.a, "x"), nOne, Temp(r.w, "xxxx", nModNegate) });
    Emit(out, nOpMad, { Dst(nTypeTemp, r.a, "y"), Temp(r.b, "xxxx"), Const(nBlendConst, "yyyy"),
                        Temp(r.a, "xxxx", nModNegate) });
    Emit(out, nOpMov, { Dst(nTypeTemp, r.a, "z"), Temp(r.b, "yyyy") });
    Emit(out, nOpMov, { Dst(nTypeTemp, r.a, "w"), Temp(r.b, "zzzz") });
    Emit(out, nOpAdd, { Dst(nTypeTemp, r.p, "yzw"), nOne, Temp(r.a, "xyzw", nModNegate) });
    Emit(out, nOpMin, { Dst(nTypeTemp, r.p, "yzw"), Temp(r.p, "xyzw"), Temp(r.a, "xyzw") });
    Emit(out, nOpMin, { Dst(nTypeTemp, r.p, "y"), Temp(r.p, "yyyy"), Temp(r.p, "zzzz") });
    Emit(out, nOpMin, { Dst(nTypeTemp, r.p, "y"), Temp(r.p, "yyyy"), Temp(r.p, "wwww") });
    Emit(out, nOpMad, { Dst(nTypeTemp, r.a, "x") | nSaturate, Temp(r.p, "yyyy"), Const(nBlendConst, "zzzz"), nOne });

    // Only the first two cascades have one past them.
    Emit(out, nOpMul, { Dst(nTypeTemp, r.a, "x"), Temp(r.a, "xxxx"), Temp(r.w, "yyyy") });
    Emit(out, nOpMov, { Dst(nTypeTemp, r.n, "xyz"), Temp(r.s, "xyzw") });
    Emit(out, nOpMov, { Dst(nTypeTemp, r.n, "w"), nOne });
    Emit(out, nOpMov, { Dst(nTypeTemp, r.w, "x"), Temp(r.a, "xxxx") });
    Emit(out, nOpAdd, { Dst(nTypeTemp, r.w, "y"), nOne, Temp(r.a, "xxxx", nModNegate) });
}

// texld dst, coord, sampler becomes the tap at the 2048 spacing, four samples past 2048. Sampled with texldl at
// level 0 inside the branch, as the shadow map has one level. Coordinate c around base, left in a.
static void EmitKernel(Tokens& out, uint32_t nSampler, uint32_t c, uint32_t nBase, const Scratch& r)
{
    const uint32_t nZero = Const(nCornerConst, "wwww");
    const uint32_t nQuarter = Const(nCornerConst, "zzzz");

    // Sharp: the base alone, which is the kernel centre.
    Emit(out, nOpIfc | nIfGreater, { Const(nModeConst, "xxxx"), Const(nModeConst, "yyyy") });
    Emit(out, nOpMov, { Dst(nTypeTemp, r.q, "xyzw"), Temp(nBase, "xyzw") });
    Emit(out, nOpMov, { Dst(nTypeTemp, r.q, "w"), nZero });
    Emit(out, nOpTexldl, { Dst(nTypeTemp, r.a, "xyzw"), Temp(r.q, "xyzw"), nSampler });
    Emit(out, nOpElse, {});

    Emit(out, nOpIfc | nIfGreater, { Const(nSpreadConst, "zzzz"), Const(nSpreadConst, "wwww") });

    // The game's step is the atlas texel, times a per cascade scale some receivers apply; k brings it to 2048.
    Emit(out, nOpAdd, { Dst(nTypeTemp, r.p, "xy"), Temp(c, "xyzw"), Temp(nBase, "xyzw", nModNegate) });
    Emit(out, nOpMad, { Dst(nTypeTemp, r.p, "xy"), Temp(r.p, "xyzw"), Const(nSpreadConst, "zzzz"), Temp(nBase, "xyzw") });
    Emit(out, nOpMov, { Dst(nTypeTemp, r.q, "z"), Temp(c, "zzzz") });
    Emit(out, nOpMov, { Dst(nTypeTemp, r.q, "w"), nZero });

    static constexpr struct { uint32_t nConst; uint32_t nModifier; } Corners[]
    {
        { nSpreadConst, 0 }, { nSpreadConst, nModNegate }, { nCornerConst, 0 }, { nCornerConst, nModNegate },
    };
    for (size_t i = 0; i < 4; i++)
    {
        const uint32_t nCorner = Const(Corners[i].nConst, "xyzw", Corners[i].nModifier);
        Emit(out, nOpAdd, { Dst(nTypeTemp, r.q, "xy"), Temp(r.p, "xyzw"), nCorner });
        Emit(out, nOpTexldl, { Dst(nTypeTemp, r.s, "xyzw"), Temp(r.q, "xyzw"), nSampler });
        if (i == 0)
            Emit(out, nOpMul, { Dst(nTypeTemp, r.a, "xyzw"), Temp(r.s, "xyzw"), nQuarter });
        else
            Emit(out, nOpMad, { Dst(nTypeTemp, r.a, "xyzw"), Temp(r.s, "xyzw"), nQuarter, Temp(r.a, "xyzw") });
    }

    Emit(out, nOpElse, {});
    Emit(out, nOpMov, { Dst(nTypeTemp, r.q, "xyzw"), Temp(c, "xyzw") });
    Emit(out, nOpMov, { Dst(nTypeTemp, r.q, "w"), nZero });
    Emit(out, nOpTexldl, { Dst(nTypeTemp, r.a, "xyzw"), Temp(r.q, "xyzw"), nSampler });
    Emit(out, nOpEndIf, {});
    Emit(out, nOpEndIf, {});
}

// The kernel tap, faded into the next cascade inside the band.
static void EmitTap(Tokens& out, const Tokens& t, const Instruction& tap, bool bBlend, const Scratch& r)
{
    const uint32_t nDst = t[tap.nAt + 1];
    const uint32_t c = t[tap.nAt + 2] & 0x7FF;
    const uint32_t nSampler = t[tap.nAt + 3];
    EmitKernel(out, nSampler, c, r.b, r);

    if (bBlend)
    {
        Emit(out, nOpIfc | nIfGreater, { Temp(r.w, "xxxx"), Const(nBlendConst, "wwww") });
        Emit(out, nOpMul, { Dst(nTypeTemp, r.e, "xyzw"), Temp(r.a, "xyzw"), Temp(r.w, "yyyy") });
        Emit(out, nOpAdd, { Dst(nTypeTemp, r.m, "xyzw"), Temp(c, "xyzw"), Temp(r.b, "xyzw", nModNegate) });
        Emit(out, nOpAdd, { Dst(nTypeTemp, r.m, "xyzw"), Temp(r.m, "xyzw"), Temp(r.n, "xyzw") });
        EmitKernel(out, nSampler, r.m, r.n, r);
        Emit(out, nOpMad, { Dst(nTypeTemp, r.a, "xyzw"), Temp(r.a, "xyzw"), Temp(r.w, "xxxx"), Temp(r.e, "xyzw") });
        Emit(out, nOpEndIf, {});
    }
    Emit(out, nOpMov, { nDst, Temp(r.a, "xyzw") });
}

static bool RewriteKernel(const DWORD* pCode, Tokens& out)
{
    if (!pCode || pCode[0] != nPixelShader30)
        return false;

    size_t nSize = 1;
    while ((pCode[nSize] & 0xFFFF) != nOpEnd || (pCode[nSize] >> 16) != 0)
    {
        const uint32_t nOpcode = pCode[nSize] & 0xFFFF;
        nSize += 1 + (nOpcode == nOpComment ? (pCode[nSize] >> 16) & 0x7FFF : (pCode[nSize] >> 24) & 0xF);
    }
    const Tokens t(pCode, pCode + nSize + 1);

    std::vector<Instruction> program;
    if (!Parse(t, program))
        return false;

    const auto usage = ScanUsage(t, program);
    const auto kernels = FindKernels(t, program);
    if (kernels.empty() || !usage.bSafe || usage.nTemps + nScratchTemps > nMaxTemps)
        return false;

    const uint32_t f = usage.nTemps;
    const Scratch r{ f, f + 1, f + 2, f + 3, f + 4, f + 5, f + 6, f + 7, f + 8 };

    // Position, depth and weights are copied out where the receiver reads them, before they are overwritten.
    struct Copy
    {
        size_t nInstruction;
        uint32_t nDst;
        uint32_t nSrc;
    };
    std::vector<Copy> copies;
    std::vector<CascadeInputs> inputs(kernels.size());
    std::vector<bool> blended(kernels.size(), false);
    for (size_t k = 0; k < kernels.size(); k++)
    {
        const size_t nFloor = k == 0 ? 0 : *std::max_element(kernels[k - 1].Taps, kernels[k - 1].Taps + 8) + 1;
        if (!FindCascadeInputs(t, program, kernels[k], nFloor, inputs[k]))
            continue;

        blended[k] = true;
        copies.push_back({ inputs[k].nPositionAt, Dst(nTypeTemp, r.n, "xy"), inputs[k].nPosition });
        copies.push_back({ inputs[k].nDepthAt, Dst(nTypeTemp, r.n, "z"), inputs[k].nDepth });
        copies.push_back({ inputs[k].nWeightsAt, Dst(nTypeTemp, r.w, "xyz"), Temp(inputs[k].nWeights, "xyzw") });
    }

    out.assign(t.begin(), t.begin() + 1);
    size_t nCursor = 1;
    auto CopyUpTo = [&](size_t nEnd)
    {
        for (size_t k = 0; k < program.size() && program[k].nAt < nEnd; k++)
        {
            if (program[k].nAt < nCursor)
                continue;
            for (const auto& copy : copies)
            {
                if (copy.nInstruction == k)
                {
                    out.insert(out.end(), t.begin() + nCursor, t.begin() + program[k].nAt);
                    Emit(out, nOpMov, { copy.nDst, copy.nSrc });
                    nCursor = program[k].nAt;
                }
            }
        }
        out.insert(out.end(), t.begin() + nCursor, t.begin() + nEnd);
        nCursor = nEnd;
    };

    for (size_t k = 0; k < kernels.size(); k++)
    {
        const auto& kernel = kernels[k];
        CopyUpTo(program[kernel.nFirstWriter].nAt);
        Emit(out, nOpMov, { Dst(nTypeTemp, r.b, "xyzw"), Temp(kernel.nBase, "xyzw") });
        if (blended[k])
            EmitCascadeBlend(out, inputs[k], r);

        size_t Order[8];
        std::copy(kernel.Taps, kernel.Taps + 8, Order);
        std::sort(Order, Order + 8);
        for (size_t tap : Order)
        {
            const auto& in = program[tap];
            CopyUpTo(in.nAt);
            EmitTap(out, t, in, blended[k], r);
            nCursor = in.nAt + 1 + in.nParams;
        }
    }
    out.insert(out.end(), t.begin() + nCursor, t.end());
    return true;
}

// CD3D9Renderer, device at +38h.
static constexpr uintptr_t nRendererDevice = 0x38;

// IDirect3DDevice9 vtable slot.
static constexpr size_t nCreatePixelShaderSlot = 106;

// Each side of the D3D9 atlas, a row of three cascades.
static constexpr float fCascadesWide = 3.0f;

static SafetyHookMid DeviceCreatedHook{};
static SafetyHookInline CreatePixelShaderHook{};

static HRESULT STDMETHODCALLTYPE CreatePixelShader(IDirect3DDevice9* pDevice, const DWORD* pCode,
                                                  IDirect3DPixelShader9** ppShader)
{
    Tokens patched;
    if (RewriteKernel(pCode, patched))
    {
        const auto* pPatched = reinterpret_cast<const DWORD*>(patched.data());
        const auto hr = CreatePixelShaderHook.stdcall<HRESULT>(pDevice, pPatched, ppShader);
        if (SUCCEEDED(hr))
            return hr;
    }
    return CreatePixelShaderHook.stdcall<HRESULT>(pDevice, pCode, ppShader);
}

// FUN_10425090, past device creation. EDI = renderer.
static void DeviceCreated(SafetyHookContext& regs)
{
    static bool bHooked = false;
    auto* pDevice = *reinterpret_cast<IDirect3DDevice9**>(regs.edi + nRendererDevice);
    if (bHooked || pDevice == nullptr)
        return;

    auto** ppVTable = *reinterpret_cast<void***>(pDevice);
    CreatePixelShaderHook = safetyhook::create_inline(ppVTable[nCreatePixelShaderSlot], CreatePixelShader);
    bHooked = true;
}

// The spread rows stay zero until the first sun pass, which keeps the soft receivers on their stock tap.
static void UpdateConstants(IDirect3DDevice9* pDevice)
{
    const auto fCascade = static_cast<float>(JackalFixSunCascadeSize());
    const bool bSharp = nShadowFiltering.load(std::memory_order_relaxed) == nFilterSharp;

    float Constants[4][4]{ { 1.0f, 3.0f, -2.0f / fBlendBand, 0.0f }, { bSharp ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f } };
    if (fCascade > 0.0f)
    {
        const float k = (std::max)(fCascade / fStockCascade, 1.0f);
        const float fSpread = std::sqrt((k * k - 1.0f) / 6.0f);
        const float fSpreadX = fSpread / (fCascade * fCascadesWide);
        const float fSpreadY = fSpread / fCascade;

        const float Corner[4]{ fSpreadX, -fSpreadY, 0.25f, 0.0f };
        const float Spread[4]{ fSpreadX, fSpreadY, k, 1.0f };
        std::memcpy(Constants[2], Corner, sizeof(Corner));
        std::memcpy(Constants[3], Spread, sizeof(Spread));
    }
    pDevice->SetPixelShaderConstantF(nBlendConst, &Constants[0][0], 4);
}

}

class ShadowFilter
{
public:
    ShadowFilter()
    {
        JackalFix::onDuniaInitEvent() += []()
        {
            BindInt(nShadowFiltering, PREF_SHADOWFILTERING);

            if (auto* p = dunia_find("8B 47 38 50 8B CF E8 ? ? ? ? 8B CF E8 ? ? ? ? 6A 00 6A 74 E8"))
                DeviceCreatedHook = safetyhook::create_mid(p, DeviceCreated);
            else
                LogWarn("Shadow filter: D3D10 device creation not found");

            if (auto* p = dunia_find("8B 57 38 52 8B CF 89 5F 08 E8 ? ? ? ? 8B CF E8 ? ? ? ? 33 F6"))
                dx9::DeviceCreatedHook = safetyhook::create_mid(p, dx9::DeviceCreated);
            else
                LogWarn("Shadow filter: D3D9 device creation not found");
        };

        JackalFix::onFrameEndDX9Event() += [](void* pDevice)
        {
            if (pDevice)
                dx9::UpdateConstants(static_cast<IDirect3DDevice9*>(pDevice));
        };

        JackalFix::onFrameEndDX10Event() += [](void* pDevice, void*)
        {
            if (pDevice)
                UpdateFilterBuffer(static_cast<ID3D10Device*>(pDevice));
        };
    }
} ShadowFilter;
