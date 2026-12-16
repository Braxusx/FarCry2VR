module;

#include <common.hxx>
#include <atomic>
#include <d3d10.h>

export module shadowresolution;

import common;
import dunia;
import settings;
import renderconfig;

// CShadowRenderer light group, stride 0x1B20.
static constexpr uintptr_t nGroupMapWidth = 0x1724;
static constexpr uintptr_t nGroupMapHeight = 0x1728;

// Light type at light+4; 0 is the sun with its three cascades side by side.
static constexpr uintptr_t nLightType = 0x04;
static constexpr uint32_t nLightTypeSun = 0;
static constexpr uint32_t nSunCascades = 3;

// InitDuniaEngine's platform global: 1 D3D9, 0xC D3D10.
static constexpr uint32_t nPlatformD3D10 = 0x0C;

// FUN_103A9FE0 frame, per light group: group and light pointers, then the slice being drawn.
static constexpr uintptr_t nFrameGroup = 0x30;
static constexpr uintptr_t nFrameLight = 0x60;
static constexpr uintptr_t nFrameSliceWidthA = 0x28;
static constexpr uintptr_t nFrameSliceWidthB = 0x2C;
static constexpr uintptr_t nFrameSliceHeightF = 0x7C;
static constexpr uintptr_t nFrameCasterHeightF = 0x378;
static constexpr uintptr_t nFrameViewportWidth = 0x37C;
static constexpr uintptr_t nFrameViewportHeight = 0x380;
static constexpr uintptr_t nFrameViewportX = 0x384;
static constexpr uintptr_t nFrameViewportY = 0x388;

// Tile matrix handed to the multiply, row major: scale at [0] and [5], offset at [12] and [13].
static constexpr size_t nTileScaleU = 0;
static constexpr size_t nTileScaleV = 5;
static constexpr size_t nTileOffsetU = 12;
static constexpr size_t nTileOffsetV = 13;

// CSingleSliceCSMParameterProvider per slice from renderer +6A40h. The far slice's TexelScale.y is the u below
// which its single slice receivers (grass) count a pixel as outside the slice, with a dirty bit to reupload it.
static constexpr uintptr_t nFarSliceProvider = 0x6A48;
static constexpr uintptr_t nProviderDirtyMask = 0x64;
static constexpr uintptr_t nProviderDirtyBit = 0x68;
static constexpr uintptr_t nProviderTexelScaleY = 0x74;
static constexpr float fRowFarSliceStart = 2.0f / 3.0f;
static constexpr float fGridFarSliceStart = 0.5f;

static std::atomic<int32_t> nShadowResolution{ 2048 };

// The sun cascade size this frame, 0 until the first sun shadow pass.
static std::atomic<uint32_t> nSunCascade{ 0 };

export uint32_t JackalFixSunCascadeSize()
{
    return nSunCascade.load(std::memory_order_relaxed);
}

static const uint32_t* pPlatform = nullptr;

static SafetyHookMid CascadeSizeHook{};
static SafetyHookMid TargetSizeHook{};
static SafetyHookMid SliceViewportHook{};
static SafetyHookMid SliceTileHook{};
static SafetyHookMid SliceRendererHook{};
static SafetyHookInline SliceFadeHook{};

static uintptr_t nSliceRenderer = 0;

// Sun cascades laid out 2x2 this frame.
static bool bGridActive = false;

// Slice size of the 2x2 grid this iteration, 0 for the stock row.
static uint32_t nGridSlice = 0;

static uint32_t* At(uintptr_t nBase, uintptr_t nOffset)
{
    return reinterpret_cast<uint32_t*>(nBase + nOffset);
}

static float* AtFloat(uintptr_t nBase, uintptr_t nOffset)
{
    return reinterpret_cast<float*>(nBase + nOffset);
}

// Grid tile of each slice. The far slice sits top right: the grass test only checks u, which still catches the
// slice to its left, and the tile below it stays empty.
static uint32_t TileColumn(uint32_t nSlice)
{
    return nSlice == 2 ? 1 : 0;
}

static uint32_t TileRow(uint32_t nSlice)
{
    return nSlice == 1 ? 1 : 0;
}

// D3D10 tops out at 8192 a side, so a row of three past 2730 is laid out 2x2 instead. D3D9 keeps the
// row: its receivers read the hardcoded 1/3 tiles in CascadedShadowScaleOffsetTile0/1.
static uint32_t GridSlice(uintptr_t nGroup, uintptr_t nLight)
{
    if (pPlatform == nullptr || *pPlatform != nPlatformD3D10)
        return 0;
    if (*At(nLight, nLightType) != nLightTypeSun)
        return 0;
    if (*At(nGroup, nGroupMapWidth) <= D3D10_REQ_TEXTURE2D_U_OR_V_DIMENSION)
        return 0;
    return *At(nGroup, nGroupMapHeight);
}

// FUN_10383A10, which builds the slice providers. ECX = renderer.
static void LatchSliceRenderer(SafetyHookContext& regs)
{
    nSliceRenderer = regs.ecx;
}

static void UpdateFarSliceStart(bool bGrid)
{
    const auto nProvider = nSliceRenderer ? *At(nSliceRenderer, nFarSliceProvider) : 0;
    if (nProvider == 0)
        return;

    const float fStart = bGrid ? fGridFarSliceStart : fRowFarSliceStart;
    auto* pStart = AtFloat(nProvider, nProviderTexelScaleY);
    if (*pStart == fStart)
        return;

    *pStart = fStart;
    auto* pDirty = *reinterpret_cast<uint64_t**>(nProvider + nProviderDirtyMask);
    *pDirty |= 1ull << *reinterpret_cast<const uint8_t*>(nProvider + nProviderDirtyBit);
}

// FUN_103AE000, sun branch, after the stock size is stored. EDI = group.
static void SetCascadeSize(SafetyHookContext& regs)
{
    const auto nSize = static_cast<uint32_t>(nShadowResolution.load(std::memory_order_relaxed));
    if (nSize > *At(regs.edi, nGroupMapHeight) && JackalFixShadowsAreUltra())
    {
        *At(regs.edi, nGroupMapWidth) = nSize * nSunCascades;
        *At(regs.edi, nGroupMapHeight) = nSize;
    }
    nSunCascade.store(*At(regs.edi, nGroupMapHeight), std::memory_order_relaxed);

    const bool bD3D10 = pPlatform != nullptr && *pPlatform == nPlatformD3D10;
    bGridActive = bD3D10 && *At(regs.edi, nGroupMapWidth) > D3D10_REQ_TEXTURE2D_U_OR_V_DIMENSION;
    UpdateFarSliceStart(bGridActive);
}

// FUN_103821D0, the slice's SingleSliceShadowFadeScaleOffset: fade = max|uv * xy + zw|, built for the row where
// slice i spans u i/3 to (i+1)/3 and all of v. Its grid tile is half of each, so the uv is mapped back first.
static void __fastcall SetSliceFade(uintptr_t nRenderer, uintptr_t, uint32_t nSlice, const float* pFade)
{
    if (!bGridActive || nSlice >= nSunCascades)
        return SliceFadeHook.thiscall<void>(nRenderer, nSlice, pFade);

    const auto fSlice = static_cast<float>(nSlice);
    const auto fColumn = static_cast<float>(TileColumn(nSlice));
    const auto fRow = static_cast<float>(TileRow(nSlice));
    // The setter loads it with MOVAPS.
    alignas(16) const float Fade[4]
    {
        pFade[0] / 1.5f,
        pFade[1] * 2.0f,
        pFade[2] + pFade[0] * (fSlice - fColumn) / 3.0f,
        pFade[3] - pFade[1] * fRow,
    };
    SliceFadeHook.thiscall<void>(nRenderer, nSlice, Fade);
}

// FUN_103A9FE0, the group's target size just loaded. EAX = group, EBX width, EDX height.
static void SetTargetSize(SafetyHookContext& regs)
{
    auto nSlice = GridSlice(regs.eax, *At(regs.esp, nFrameLight));
    if (nSlice == 0)
        return;

    regs.ebx = nSlice * 2;
    regs.edx = nSlice * 2;
}

// Per slice, after the stock viewport is stored. EBX = slice index.
static void SetSliceViewport(SafetyHookContext& regs)
{
    nGridSlice = GridSlice(*At(regs.esp, nFrameGroup), *At(regs.esp, nFrameLight));
    if (nGridSlice == 0)
        return;

    const auto fSlice = static_cast<float>(nGridSlice);
    *AtFloat(regs.esp, nFrameSliceWidthA) = fSlice;
    *AtFloat(regs.esp, nFrameSliceWidthB) = fSlice;
    *AtFloat(regs.esp, nFrameSliceHeightF) = fSlice;
    *AtFloat(regs.esp, nFrameCasterHeightF) = fSlice;

    *At(regs.esp, nFrameViewportWidth) = nGridSlice;
    *At(regs.esp, nFrameViewportHeight) = nGridSlice;
    *At(regs.esp, nFrameViewportX) = TileColumn(regs.ebx) * nGridSlice;
    *At(regs.esp, nFrameViewportY) = TileRow(regs.ebx) * nGridSlice;
}

// Stock tile is a 1/3 wide column at i/3. ECX = tile matrix, EBX = slice index.
static void SetSliceTile(SafetyHookContext& regs)
{
    if (nGridSlice == 0)
        return;

    auto* pTile = reinterpret_cast<float*>(regs.ecx);
    pTile[nTileScaleU] = 0.5f;
    pTile[nTileScaleV] *= 0.5f;
    pTile[nTileOffsetU] = static_cast<float>(TileColumn(regs.ebx)) * 0.5f;
    pTile[nTileOffsetV] += static_cast<float>(TileRow(regs.ebx)) * 0.5f;
}

class ShadowResolution
{
public:
    ShadowResolution()
    {
        JackalFix::onDuniaInitEvent() += []()
        {
            BindInt(nShadowResolution, PREF_SHADOWRESOLUTION);

            if (auto* p = dunia_find("74 0C C7 05 ? ? ? ? 0C 00 00 00 EB 5A", 4))
                pPlatform = *reinterpret_cast<const uint32_t**>(p);

            // Sun cascade size, then the D3D10 grid: target, viewport and tile of each slice.
            if (auto* p = dunia_find("8B 90 C8 07 00 00 89 97 28 17 00 00 80 7B 0B 00", 12))
                CascadeSizeHook = safetyhook::create_mid(p, SetCascadeSize);

            if (auto* p = dunia_find("8B 98 24 17 00 00 8B 90 28 17 00 00 89 5C 24 70", 12))
                TargetSizeHook = safetyhook::create_mid(p, SetTargetSize);

            if (auto* p = dunia_find("C7 84 24 88 03 00 00 00 00 00 00 89 44 24 10 89 4F 30", 15))
                SliceViewportHook = safetyhook::create_mid(p, SetSliceViewport);

            if (auto* p = dunia_find("8D 8C 24 34 02 00 00 89 94 24 68 02 00 00 E8", 14))
                SliceTileHook = safetyhook::create_mid(p, SetSliceTile);

            if (auto* p = dunia_find("0F 28 44 24 18 56 57 89 4C 24 1C", 7))
                SliceRendererHook = safetyhook::create_mid(p, LatchSliceRenderer);

            if (auto* p = dunia_find("55 8B EC 83 E4 F0 8B 45 08 83 EC 08 56 8B B4 81 40 6A 00 00 0F B6 8E D8 00 00 00"))
                SliceFadeHook = safetyhook::create_inline(p, SetSliceFade);
        };
    }
} ShadowResolution;
