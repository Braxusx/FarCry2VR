module;

#include <common.hxx>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <d3d9.h>
#include <d3d10.h>
#include <d3dcompiler.h>

export module framecapture;

import common;
import settings;
import debug;

// One frame, frame end to frame end: a line per draw and clear in frame.txt, each render target
// saved as the frame moves off it, the finished backbuffer last. D3D9 shaders as disassembly.

template<typename T>
static void SafeRelease(T*& ptr)
{
    if (ptr) { ptr->Release(); ptr = nullptr; }
}

static int nCaptureKey = 0;
static bool bKeyLatch = false;

static FILE* pLog = nullptr;
static std::filesystem::path CaptureDir;
static uint32_t nIndex = 0;
static std::unordered_set<void*> SavedShaders;

// Larger side kept at or under this; a 12288 wide shadow atlas is 200 MB as a bitmap.
static constexpr uint32_t nMaxSavedSide = 4096;

// Pixels

enum class Layout
{
    Unknown,
    BGRA8,
    RGBA8,
    BGR10A2,
    RGB10A2,
    RGBA16F,
    RGBA16,
    RGBA32F,
    RG16F,
    R11G11B10F,
    R32F,
    R16F,
    R8,
};

static float HalfToFloat(uint16_t h)
{
    const uint32_t nSign = (h & 0x8000u) << 16;
    const uint32_t nExp = (h >> 10) & 0x1F;
    const uint32_t nMant = h & 0x3FF;
    if (nExp == 0)
        return (nSign ? -1.0f : 1.0f) * std::ldexp(static_cast<float>(nMant), -24);

    const uint32_t nBits = nSign | ((nExp == 31 ? 255 : nExp + 112) << 23) | (nMant << 13);
    float f;
    std::memcpy(&f, &nBits, sizeof(f));
    return f;
}

// Packed small floats: 5 bit exponent, no sign.
static float SmallFloat(uint32_t nBits, uint32_t nMantBits)
{
    const uint32_t nExp = nBits >> nMantBits;
    const uint32_t nMant = nBits & ((1u << nMantBits) - 1);
    if (nExp == 0)
        return std::ldexp(static_cast<float>(nMant), -14 - static_cast<int>(nMantBits));
    return std::ldexp(1.0f + static_cast<float>(nMant) / static_cast<float>(1u << nMantBits), static_cast<int>(nExp) - 15);
}

static uint8_t Byte(float f)
{
    return static_cast<uint8_t>(std::clamp(f, 0.0f, 1.0f) * 255.0f + 0.5f);
}

static uint32_t BytesPerPixel(Layout eLayout)
{
    switch (eLayout)
    {
    case Layout::RGBA16F:
    case Layout::RGBA16:
        return 8;
    case Layout::RGBA32F:
        return 16;
    case Layout::R16F:
        return 2;
    case Layout::R8:
        return 1;
    default:
        return 4;
    }
}

// One texel as BGRA8.
static void ToBgra(Layout eLayout, const uint8_t* p, uint8_t* pOut)
{
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
    uint32_t n = 0;
    if (BytesPerPixel(eLayout) >= sizeof(n))
        std::memcpy(&n, p, sizeof(n));

    switch (eLayout)
    {
    case Layout::BGRA8:
        pOut[0] = p[0];
        pOut[1] = p[1];
        pOut[2] = p[2];
        pOut[3] = 255;
        return;
    case Layout::RGBA8:
        pOut[0] = p[2];
        pOut[1] = p[1];
        pOut[2] = p[0];
        pOut[3] = 255;
        return;
    case Layout::BGR10A2:
        b = (n & 0x3FF) / 1023.0f;
        g = ((n >> 10) & 0x3FF) / 1023.0f;
        r = ((n >> 20) & 0x3FF) / 1023.0f;
        break;
    case Layout::RGB10A2:
        r = (n & 0x3FF) / 1023.0f;
        g = ((n >> 10) & 0x3FF) / 1023.0f;
        b = ((n >> 20) & 0x3FF) / 1023.0f;
        break;
    case Layout::RGBA16F:
    {
        const auto* h = reinterpret_cast<const uint16_t*>(p);
        r = HalfToFloat(h[0]);
        g = HalfToFloat(h[1]);
        b = HalfToFloat(h[2]);
        break;
    }
    case Layout::RGBA16:
    {
        const auto* u = reinterpret_cast<const uint16_t*>(p);
        r = u[0] / 65535.0f;
        g = u[1] / 65535.0f;
        b = u[2] / 65535.0f;
        break;
    }
    case Layout::RGBA32F:
    {
        const auto* f = reinterpret_cast<const float*>(p);
        r = f[0];
        g = f[1];
        b = f[2];
        break;
    }
    case Layout::RG16F:
    {
        const auto* h = reinterpret_cast<const uint16_t*>(p);
        r = HalfToFloat(h[0]);
        g = HalfToFloat(h[1]);
        break;
    }
    case Layout::R11G11B10F:
        r = SmallFloat(n & 0x7FF, 6);
        g = SmallFloat((n >> 11) & 0x7FF, 6);
        b = SmallFloat((n >> 22) & 0x3FF, 5);
        break;
    case Layout::R32F:
    {
        float f;
        std::memcpy(&f, p, sizeof(f));
        r = g = b = f;
        break;
    }
    case Layout::R16F:
        r = g = b = HalfToFloat(*reinterpret_cast<const uint16_t*>(p));
        break;
    case Layout::R8:
        r = g = b = p[0] / 255.0f;
        break;
    default:
        break;
    }

    pOut[0] = Byte(b);
    pOut[1] = Byte(g);
    pOut[2] = Byte(r);
    pOut[3] = 255;
}

// 32 bit top down BMP, point sampled when a side is over the cap.
static void WriteBmp(const char* szName, Layout eLayout, const uint8_t* pBits, uint32_t nPitch, uint32_t w, uint32_t h)
{
    const uint32_t nStep = ((std::max)(w, h) + nMaxSavedSide - 1) / nMaxSavedSide;
    const uint32_t nOutW = w / nStep;
    const uint32_t nOutH = h / nStep;
    const uint32_t nBpp = BytesPerPixel(eLayout);

    std::vector<uint8_t> vPixels(static_cast<size_t>(nOutW) * nOutH * 4);
    for (uint32_t y = 0; y < nOutH; y++)
    {
        const auto* pRow = pBits + static_cast<size_t>(y) * nStep * nPitch;
        for (uint32_t x = 0; x < nOutW; x++)
            ToBgra(eLayout, pRow + static_cast<size_t>(x) * nStep * nBpp, &vPixels[(static_cast<size_t>(y) * nOutW + x) * 4]);
    }

    BITMAPFILEHEADER file{};
    BITMAPINFOHEADER info{};
    file.bfType = 0x4D42; // "BM"
    file.bfOffBits = sizeof(file) + sizeof(info);
    file.bfSize = file.bfOffBits + static_cast<DWORD>(vPixels.size());
    info.biSize = sizeof(info);
    info.biWidth = static_cast<LONG>(nOutW);
    info.biHeight = -static_cast<LONG>(nOutH); // top down
    info.biPlanes = 1;
    info.biBitCount = 32;
    info.biSizeImage = static_cast<DWORD>(vPixels.size());

    FILE* f = _wfopen((CaptureDir / (std::string(szName) + ".bmp")).c_str(), L"wb");
    if (!f)
        return;
    fwrite(&file, sizeof(file), 1, f);
    fwrite(&info, sizeof(info), 1, f);
    fwrite(vPixels.data(), 1, vPixels.size(), f);
    fclose(f);
}

// Capture lifetime

static bool Capturing()
{
    return pLog != nullptr;
}

static void Start()
{
    SYSTEMTIME tm{};
    GetLocalTime(&tm);
    char szStamp[32];
    snprintf(szStamp, sizeof(szStamp), "%02u%02u%02u", tm.wHour, tm.wMinute, tm.wSecond);

    std::error_code ec;
    CaptureDir = GetThisModulePath() / "captures" / szStamp;
    std::filesystem::create_directories(CaptureDir, ec);

    pLog = _wfopen((CaptureDir / "frame.txt").c_str(), L"w");
    nIndex = 0;
    SavedShaders.clear();
}

static void Stop()
{
    if (pLog)
        fclose(pLog);
    pLog = nullptr;
}

// Frame end, after everything else drawn there: true when this frame end is the capture's last.
static bool UpdateCapture()
{
    if (Capturing())
        return true;

    DWORD nProcess = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &nProcess);
    const bool bDown = nCaptureKey != 0 && nProcess == GetCurrentProcessId()
        && (GetAsyncKeyState(nCaptureKey) & 0x8000) != 0;

    if (bDown && !bKeyLatch)
        Start();

    bKeyLatch = bDown;
    return false;
}

// Disassembly for D3D9 shaders, through the system compiler.
using D3DDisassemble_t = HRESULT(WINAPI*)(LPCVOID, SIZE_T, UINT, LPCSTR, ID3DBlob**);

static D3DDisassemble_t Disassembler()
{
    static auto pDisassemble = []() -> D3DDisassemble_t
    {
        auto hModule = LoadLibraryW(L"d3dcompiler_47.dll");
        if (!hModule)
            hModule = LoadLibraryW(L"d3dcompiler_43.dll");
        return hModule ? reinterpret_cast<D3DDisassemble_t>(GetProcAddress(hModule, "D3DDisassemble")) : nullptr;
    }();
    return pDisassemble;
}

// Direct3D 9

namespace dx9
{

static IDirect3DSurface9* pLastTarget = nullptr;

static Layout LayoutOf(D3DFORMAT eFormat)
{
    switch (eFormat)
    {
    case D3DFMT_A8R8G8B8:
    case D3DFMT_X8R8G8B8:
        return Layout::BGRA8;
    case D3DFMT_A8B8G8R8:
    case D3DFMT_X8B8G8R8:
        return Layout::RGBA8;
    case D3DFMT_A2R10G10B10:
        return Layout::BGR10A2;
    case D3DFMT_A2B10G10R10:
        return Layout::RGB10A2;
    case D3DFMT_A16B16G16R16F:
        return Layout::RGBA16F;
    case D3DFMT_A16B16G16R16:
        return Layout::RGBA16;
    case D3DFMT_A32B32G32R32F:
        return Layout::RGBA32F;
    case D3DFMT_G16R16F:
        return Layout::RG16F;
    case D3DFMT_R32F:
        return Layout::R32F;
    case D3DFMT_R16F:
        return Layout::R16F;
    case D3DFMT_L8:
    case D3DFMT_A8:
        return Layout::R8;
    default:
        return Layout::Unknown;
    }
}

static void SaveSurface(IDirect3DDevice9* pDevice, IDirect3DSurface9* pSurface, const char* szName)
{
    D3DSURFACE_DESC desc{};
    pSurface->GetDesc(&desc);

    const auto eLayout = LayoutOf(desc.Format);
    if (eLayout == Layout::Unknown)
    {
        fprintf(pLog, "     %s not saved, format %u\n", szName, desc.Format);
        return;
    }

    // GetRenderTargetData wants a single sample source.
    IDirect3DSurface9* pResolved = nullptr;
    auto* pSource = pSurface;
    if (desc.MultiSampleType != D3DMULTISAMPLE_NONE)
    {
        if (FAILED(pDevice->CreateRenderTarget(desc.Width, desc.Height, desc.Format, D3DMULTISAMPLE_NONE, 0, FALSE,
                                               &pResolved, nullptr))
            || FAILED(pDevice->StretchRect(pSurface, nullptr, pResolved, nullptr, D3DTEXF_NONE)))
        {
            SafeRelease(pResolved);
            return;
        }
        pSource = pResolved;
    }

    IDirect3DSurface9* pSystem = nullptr;
    D3DLOCKED_RECT locked{};
    if (SUCCEEDED(pDevice->CreateOffscreenPlainSurface(desc.Width, desc.Height, desc.Format, D3DPOOL_SYSTEMMEM,
                                                       &pSystem, nullptr))
        && SUCCEEDED(pDevice->GetRenderTargetData(pSource, pSystem))
        && SUCCEEDED(pSystem->LockRect(&locked, nullptr, D3DLOCK_READONLY)))
    {
        WriteBmp(szName, eLayout, static_cast<const uint8_t*>(locked.pBits), locked.Pitch, desc.Width, desc.Height);
        pSystem->UnlockRect();
    }

    SafeRelease(pSystem);
    SafeRelease(pResolved);
}

// The frame moves to another target: save the one it leaves.
static void StepTarget(IDirect3DDevice9* pDevice, IDirect3DSurface9* pTarget)
{
    if (pTarget == pLastTarget)
        return;

    if (pLastTarget)
    {
        char szName[48];
        snprintf(szName, sizeof(szName), "%04u_%p", nIndex, static_cast<void*>(pLastTarget));
        SaveSurface(pDevice, pLastTarget, szName);
        pLastTarget->Release();
    }

    pLastTarget = pTarget;
    if (pLastTarget)
        pLastTarget->AddRef();
}

template<typename Shader>
static void SaveShader(const char* szKind, Shader* pShader)
{
    if (!pShader || !SavedShaders.insert(pShader).second)
        return;

    UINT nSize = 0;
    auto pDisassemble = Disassembler();
    if (!pDisassemble || FAILED(pShader->GetFunction(nullptr, &nSize)) || nSize == 0)
        return;

    std::vector<uint8_t> vCode(nSize);
    ID3DBlob* pText = nullptr;
    if (SUCCEEDED(pShader->GetFunction(vCode.data(), &nSize))
        && SUCCEEDED(pDisassemble(vCode.data(), nSize, 0, nullptr, &pText)) && pText)
    {
        char szName[48];
        snprintf(szName, sizeof(szName), "%s_%p.asm", szKind, static_cast<void*>(pShader));
        if (FILE* f = _wfopen((CaptureDir / szName).c_str(), L"w"))
        {
            fwrite(pText->GetBufferPointer(), 1, pText->GetBufferSize() - 1, f);
            fclose(f);
        }
    }
    SafeRelease(pText);
}

static void LogDraw(IDirect3DDevice9* pDevice, const char* szKind, uint32_t nPrim, uint32_t nCount)
{
    IDirect3DSurface9* pTarget = nullptr;
    IDirect3DSurface9* pDepth = nullptr;
    IDirect3DVertexShader9* pVertex = nullptr;
    IDirect3DPixelShader9* pPixel = nullptr;
    pDevice->GetRenderTarget(0, &pTarget);
    pDevice->GetDepthStencilSurface(&pDepth);
    pDevice->GetVertexShader(&pVertex);
    pDevice->GetPixelShader(&pPixel);

    StepTarget(pDevice, pTarget);

    D3DSURFACE_DESC desc{};
    if (pTarget)
        pTarget->GetDesc(&desc);

    fprintf(pLog, "%04u %s prim %u count %u rt %p %ux%u fmt %u ds %p vs %p ps %p", nIndex++, szKind, nPrim, nCount,
            static_cast<void*>(pTarget), desc.Width, desc.Height, desc.Format, static_cast<void*>(pDepth),
            static_cast<void*>(pVertex), static_cast<void*>(pPixel));

    for (DWORD i = 0; i < 8; i++)
    {
        IDirect3DBaseTexture9* pTexture = nullptr;
        pDevice->GetTexture(i, &pTexture);
        if (pTexture)
            fprintf(pLog, " t%lu %p", i, static_cast<void*>(pTexture));
        SafeRelease(pTexture);
    }
    fputc('\n', pLog);

    SaveShader("vs", pVertex);
    SaveShader("ps", pPixel);

    SafeRelease(pPixel);
    SafeRelease(pVertex);
    SafeRelease(pDepth);
    SafeRelease(pTarget);
}

// IDirect3DDevice9 vtable slots.
static constexpr size_t nClearSlot = 43;
static constexpr size_t nDrawPrimitiveSlot = 81;
static constexpr size_t nDrawIndexedPrimitiveSlot = 82;
static constexpr size_t nDrawPrimitiveUPSlot = 83;
static constexpr size_t nDrawIndexedPrimitiveUPSlot = 84;

static SafetyHookInline ClearHook{};
static SafetyHookInline DrawPrimitiveHook{};
static SafetyHookInline DrawIndexedPrimitiveHook{};
static SafetyHookInline DrawPrimitiveUPHook{};
static SafetyHookInline DrawIndexedPrimitiveUPHook{};

static HRESULT __stdcall Clear(IDirect3DDevice9* pDevice, DWORD nCount, const D3DRECT* pRects, DWORD nFlags,
                               D3DCOLOR nColor, float fZ, DWORD nStencil)
{
    if (Capturing())
        LogDraw(pDevice, "clear", nFlags, nColor);
    return ClearHook.stdcall<HRESULT>(pDevice, nCount, pRects, nFlags, nColor, fZ, nStencil);
}

static HRESULT __stdcall DrawPrimitive(IDirect3DDevice9* pDevice, D3DPRIMITIVETYPE ePrim, UINT nStart, UINT nCount)
{
    if (Capturing())
        LogDraw(pDevice, "draw", ePrim, nCount);
    return DrawPrimitiveHook.stdcall<HRESULT>(pDevice, ePrim, nStart, nCount);
}

static HRESULT __stdcall DrawIndexedPrimitive(IDirect3DDevice9* pDevice, D3DPRIMITIVETYPE ePrim, INT nBase,
                                              UINT nMin, UINT nVertices, UINT nStart, UINT nCount)
{
    if (Capturing())
        LogDraw(pDevice, "draw indexed", ePrim, nCount);
    return DrawIndexedPrimitiveHook.stdcall<HRESULT>(pDevice, ePrim, nBase, nMin, nVertices, nStart, nCount);
}

static HRESULT __stdcall DrawPrimitiveUP(IDirect3DDevice9* pDevice, D3DPRIMITIVETYPE ePrim, UINT nCount,
                                         const void* pData, UINT nStride)
{
    if (Capturing())
        LogDraw(pDevice, "draw up", ePrim, nCount);
    return DrawPrimitiveUPHook.stdcall<HRESULT>(pDevice, ePrim, nCount, pData, nStride);
}

static HRESULT __stdcall DrawIndexedPrimitiveUP(IDirect3DDevice9* pDevice, D3DPRIMITIVETYPE ePrim, UINT nMin,
                                                UINT nVertices, UINT nCount, const void* pIndices,
                                                D3DFORMAT eIndexFormat, const void* pData, UINT nStride)
{
    if (Capturing())
        LogDraw(pDevice, "draw indexed up", ePrim, nCount);
    return DrawIndexedPrimitiveUPHook.stdcall<HRESULT>(pDevice, ePrim, nMin, nVertices, nCount, pIndices,
                                                       eIndexFormat, pData, nStride);
}

static void Install(IDirect3DDevice9* pDevice)
{
    auto** ppVTable = *reinterpret_cast<void***>(pDevice);
    ClearHook = safetyhook::create_inline(ppVTable[nClearSlot], Clear);
    DrawPrimitiveHook = safetyhook::create_inline(ppVTable[nDrawPrimitiveSlot], DrawPrimitive);
    DrawIndexedPrimitiveHook = safetyhook::create_inline(ppVTable[nDrawIndexedPrimitiveSlot], DrawIndexedPrimitive);
    DrawPrimitiveUPHook = safetyhook::create_inline(ppVTable[nDrawPrimitiveUPSlot], DrawPrimitiveUP);
    DrawIndexedPrimitiveUPHook = safetyhook::create_inline(ppVTable[nDrawIndexedPrimitiveUPSlot],
                                                           DrawIndexedPrimitiveUP);
}

static void FrameEnd(IDirect3DDevice9* pDevice)
{
    static bool bInstalled = false;
    if (!std::exchange(bInstalled, true))
        Install(pDevice);

    if (!UpdateCapture())
        return;

    IDirect3DSurface9* pBackBuffer = nullptr;
    if (SUCCEEDED(pDevice->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &pBackBuffer)) && pBackBuffer)
    {
        StepTarget(pDevice, nullptr);
        SaveSurface(pDevice, pBackBuffer, "final");
        pBackBuffer->Release();
    }
    Stop();
}

}

// Direct3D 10

namespace dx10
{

static ID3D10Resource* pLastTarget = nullptr;

static Layout LayoutOf(DXGI_FORMAT eFormat)
{
    switch (eFormat)
    {
    case DXGI_FORMAT_B8G8R8A8_UNORM:
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
    case DXGI_FORMAT_B8G8R8A8_TYPELESS:
    case DXGI_FORMAT_B8G8R8X8_UNORM:
        return Layout::BGRA8;
    case DXGI_FORMAT_R8G8B8A8_UNORM:
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
    case DXGI_FORMAT_R8G8B8A8_TYPELESS:
        return Layout::RGBA8;
    case DXGI_FORMAT_R10G10B10A2_UNORM:
    case DXGI_FORMAT_R10G10B10A2_TYPELESS:
        return Layout::RGB10A2;
    case DXGI_FORMAT_R16G16B16A16_FLOAT:
    case DXGI_FORMAT_R16G16B16A16_TYPELESS:
        return Layout::RGBA16F;
    case DXGI_FORMAT_R16G16B16A16_UNORM:
        return Layout::RGBA16;
    case DXGI_FORMAT_R32G32B32A32_FLOAT:
    case DXGI_FORMAT_R32G32B32A32_TYPELESS:
        return Layout::RGBA32F;
    case DXGI_FORMAT_R16G16_FLOAT:
    case DXGI_FORMAT_R16G16_TYPELESS:
        return Layout::RG16F;
    case DXGI_FORMAT_R11G11B10_FLOAT:
        return Layout::R11G11B10F;
    case DXGI_FORMAT_R32_FLOAT:
    case DXGI_FORMAT_R32_TYPELESS:
        return Layout::R32F;
    case DXGI_FORMAT_R16_FLOAT:
    case DXGI_FORMAT_R16_TYPELESS:
        return Layout::R16F;
    case DXGI_FORMAT_R8_UNORM:
    case DXGI_FORMAT_R8_TYPELESS:
    case DXGI_FORMAT_A8_UNORM:
        return Layout::R8;
    default:
        return Layout::Unknown;
    }
}

// ResolveSubresource wants a typed format.
static DXGI_FORMAT TypedOf(DXGI_FORMAT eFormat)
{
    switch (eFormat)
    {
    case DXGI_FORMAT_R8G8B8A8_TYPELESS: return DXGI_FORMAT_R8G8B8A8_UNORM;
    case DXGI_FORMAT_B8G8R8A8_TYPELESS: return DXGI_FORMAT_B8G8R8A8_UNORM;
    case DXGI_FORMAT_R10G10B10A2_TYPELESS: return DXGI_FORMAT_R10G10B10A2_UNORM;
    case DXGI_FORMAT_R16G16B16A16_TYPELESS: return DXGI_FORMAT_R16G16B16A16_FLOAT;
    case DXGI_FORMAT_R32G32B32A32_TYPELESS: return DXGI_FORMAT_R32G32B32A32_FLOAT;
    case DXGI_FORMAT_R16G16_TYPELESS: return DXGI_FORMAT_R16G16_FLOAT;
    case DXGI_FORMAT_R32_TYPELESS: return DXGI_FORMAT_R32_FLOAT;
    case DXGI_FORMAT_R16_TYPELESS: return DXGI_FORMAT_R16_FLOAT;
    case DXGI_FORMAT_R8_TYPELESS: return DXGI_FORMAT_R8_UNORM;
    default: return eFormat;
    }
}

static void SaveResource(ID3D10Device* pDevice, ID3D10Resource* pResource, const char* szName)
{
    ID3D10Texture2D* pTexture = nullptr;
    if (FAILED(pResource->QueryInterface(__uuidof(ID3D10Texture2D), reinterpret_cast<void**>(&pTexture))))
        return;

    D3D10_TEXTURE2D_DESC desc{};
    pTexture->GetDesc(&desc);

    const auto eLayout = LayoutOf(desc.Format);
    if (eLayout == Layout::Unknown)
    {
        fprintf(pLog, "     %s not saved, format %u\n", szName, desc.Format);
        SafeRelease(pTexture);
        return;
    }

    D3D10_TEXTURE2D_DESC copy = desc;
    copy.MipLevels = 1;
    copy.ArraySize = 1;
    copy.SampleDesc = { 1, 0 };
    copy.MiscFlags = 0;

    // Single sample first, then a staging copy to map.
    ID3D10Texture2D* pResolved = nullptr;
    ID3D10Texture2D* pSource = pTexture;
    if (desc.SampleDesc.Count > 1)
    {
        D3D10_TEXTURE2D_DESC resolved = copy;
        resolved.Format = TypedOf(desc.Format);
        resolved.Usage = D3D10_USAGE_DEFAULT;
        resolved.BindFlags = 0;
        resolved.CPUAccessFlags = 0;
        if (FAILED(pDevice->CreateTexture2D(&resolved, nullptr, &pResolved)))
        {
            SafeRelease(pTexture);
            return;
        }
        pDevice->ResolveSubresource(pResolved, 0, pTexture, 0, resolved.Format);
        pSource = pResolved;
        copy.Format = resolved.Format;
    }

    copy.Usage = D3D10_USAGE_STAGING;
    copy.BindFlags = 0;
    copy.CPUAccessFlags = D3D10_CPU_ACCESS_READ;

    ID3D10Texture2D* pStaging = nullptr;
    D3D10_MAPPED_TEXTURE2D mapped{};
    if (SUCCEEDED(pDevice->CreateTexture2D(&copy, nullptr, &pStaging)))
    {
        pDevice->CopySubresourceRegion(pStaging, 0, 0, 0, 0, pSource, 0, nullptr);
        if (SUCCEEDED(pStaging->Map(0, D3D10_MAP_READ, 0, &mapped)))
        {
            WriteBmp(szName, eLayout, static_cast<const uint8_t*>(mapped.pData), mapped.RowPitch, desc.Width,
                     desc.Height);
            pStaging->Unmap(0);
        }
    }

    SafeRelease(pStaging);
    SafeRelease(pResolved);
    SafeRelease(pTexture);
}

static void StepTarget(ID3D10Device* pDevice, ID3D10Resource* pTarget)
{
    if (pTarget == pLastTarget)
        return;

    if (pLastTarget)
    {
        char szName[48];
        snprintf(szName, sizeof(szName), "%04u_%p", nIndex, static_cast<void*>(pLastTarget));
        SaveResource(pDevice, pLastTarget, szName);
        pLastTarget->Release();
    }

    pLastTarget = pTarget;
    if (pLastTarget)
        pLastTarget->AddRef();
}

// First vec4 of the pixel shader's slot 0 buffer; for the alpha tested materials that is AlphaValues.
static void LogPixelConstants(ID3D10Device* pDevice)
{
    ID3D10Buffer* pBuffer = nullptr;
    pDevice->PSGetConstantBuffers(0, 1, &pBuffer);
    if (!pBuffer)
        return;

    D3D10_BUFFER_DESC desc{};
    desc.ByteWidth = 16;
    desc.Usage = D3D10_USAGE_STAGING;
    desc.CPUAccessFlags = D3D10_CPU_ACCESS_READ;

    ID3D10Buffer* pStaging = nullptr;
    if (SUCCEEDED(pDevice->CreateBuffer(&desc, nullptr, &pStaging)))
    {
        D3D10_BOX box{ 0, 0, 0, 16, 1, 1 };
        pDevice->CopySubresourceRegion(pStaging, 0, 0, 0, 0, pBuffer, 0, &box);
        float* pValues = nullptr;
        if (SUCCEEDED(pStaging->Map(D3D10_MAP_READ, 0, reinterpret_cast<void**>(&pValues))))
        {
            fprintf(pLog, " cb0 %.3f %.3f %.3f %.3f", pValues[0], pValues[1], pValues[2], pValues[3]);
            pStaging->Unmap();
        }
    }

    SafeRelease(pStaging);
    SafeRelease(pBuffer);
}

// Grass vertex $Globals (368 bytes) registers 5 to 17: slice index, mask, texel scale, single slice matrices, fades.
static void LogSliceConstants(ID3D10Device* pDevice)
{
    static constexpr UINT nGrassGlobalsSize = 368;
    static constexpr UINT nFirst = 5 * 16;
    static constexpr UINT nBytes = 13 * 16;

    ID3D10Buffer* pBuffer = nullptr;
    pDevice->VSGetConstantBuffers(0, 1, &pBuffer);
    D3D10_BUFFER_DESC globals{};
    if (pBuffer)
        pBuffer->GetDesc(&globals);

    D3D10_BUFFER_DESC desc{};
    desc.ByteWidth = nBytes;
    desc.Usage = D3D10_USAGE_STAGING;
    desc.CPUAccessFlags = D3D10_CPU_ACCESS_READ;

    ID3D10Buffer* pStaging = nullptr;
    if (globals.ByteWidth == nGrassGlobalsSize && SUCCEEDED(pDevice->CreateBuffer(&desc, nullptr, &pStaging)))
    {
        D3D10_BOX box{ nFirst, 0, 0, nFirst + nBytes, 1, 1 };
        pDevice->CopySubresourceRegion(pStaging, 0, 0, 0, 0, pBuffer, 0, &box);
        float* pValues = nullptr;
        if (SUCCEEDED(pStaging->Map(D3D10_MAP_READ, 0, reinterpret_cast<void**>(&pValues))))
        {
            fprintf(pLog, " slice");
            for (UINT i = 0; i < nBytes / 4; i++)
                fprintf(pLog, " %g", pValues[i]);
            pStaging->Unmap();
        }
    }

    SafeRelease(pStaging);
    SafeRelease(pBuffer);
}

// NewLightingDataProvider's shadow registers 7 to 24, from whichever of the first three slots holds it.
static void LogCascadeConstants(ID3D10Device* pDevice)
{
    static constexpr UINT nLightingSize = 400;
    static constexpr UINT nFirst = 7 * 16;
    static constexpr UINT nBytes = 18 * 16;

    ID3D10Buffer* pBuffers[3]{};
    pDevice->PSGetConstantBuffers(0, 3, pBuffers);
    for (UINT nSlot = 0; nSlot < 3; nSlot++)
    {
        D3D10_BUFFER_DESC lighting{};
        if (pBuffers[nSlot])
            pBuffers[nSlot]->GetDesc(&lighting);
        if (lighting.ByteWidth != nLightingSize)
            continue;

        D3D10_BUFFER_DESC desc{};
        desc.ByteWidth = nBytes;
        desc.Usage = D3D10_USAGE_STAGING;
        desc.CPUAccessFlags = D3D10_CPU_ACCESS_READ;

        ID3D10Buffer* pStaging = nullptr;
        if (SUCCEEDED(pDevice->CreateBuffer(&desc, nullptr, &pStaging)))
        {
            D3D10_BOX box{ nFirst, 0, 0, nFirst + nBytes, 1, 1 };
            pDevice->CopySubresourceRegion(pStaging, 0, 0, 0, 0, pBuffers[nSlot], 0, &box);
            float* pValues = nullptr;
            if (SUCCEEDED(pStaging->Map(D3D10_MAP_READ, 0, reinterpret_cast<void**>(&pValues))))
            {
                fprintf(pLog, " cascades%u", nSlot);
                for (UINT i = 0; i < nBytes / 4; i++)
                    fprintf(pLog, " %g", pValues[i]);
                pStaging->Unmap();
            }
        }
        SafeRelease(pStaging);
        break;
    }

    for (auto*& pBuffer : pBuffers)
        SafeRelease(pBuffer);
}

static void LogOutputStates(ID3D10Device* pDevice, ID3D10Resource* pTarget)
{
    ID3D10BlendState* pBlend = nullptr;
    FLOAT factor[4]{};
    UINT nMask = 0;
    pDevice->OMGetBlendState(&pBlend, factor, &nMask);
    if (pBlend)
    {
        D3D10_BLEND_DESC desc{};
        pBlend->GetDesc(&desc);
        fprintf(pLog, " a2c %d blend %d", desc.AlphaToCoverageEnable, desc.BlendEnable[0]);
    }

    ID3D10DepthStencilState* pDepth = nullptr;
    UINT nRef = 0;
    pDevice->OMGetDepthStencilState(&pDepth, &nRef);
    if (pDepth)
    {
        D3D10_DEPTH_STENCIL_DESC desc{};
        pDepth->GetDesc(&desc);
        fprintf(pLog, " zfunc %d zwrite %d", desc.DepthFunc, desc.DepthWriteMask);
    }

    ID3D10Texture2D* pTexture = nullptr;
    if (pTarget && SUCCEEDED(pTarget->QueryInterface(__uuidof(ID3D10Texture2D), reinterpret_cast<void**>(&pTexture))))
    {
        D3D10_TEXTURE2D_DESC desc{};
        pTexture->GetDesc(&desc);
        fprintf(pLog, " samples %u", desc.SampleDesc.Count);
    }

    SafeRelease(pTexture);
    SafeRelease(pDepth);
    SafeRelease(pBlend);
}

// Bytecode of every shader created since the device appeared, so a capture can save the ones it draws with.
static std::mutex CodeLock;
static std::unordered_map<void*, std::vector<uint8_t>> ShaderCode;

static void RememberCode(void* pShader, const void* pCode, SIZE_T nSize)
{
    const auto* pBytes = static_cast<const uint8_t*>(pCode);
    std::lock_guard lock(CodeLock);
    ShaderCode[pShader].assign(pBytes, pBytes + nSize);
}

static void SaveCode(const char* szKind, void* pShader)
{
    if (!pShader || !SavedShaders.insert(pShader).second)
        return;

    std::lock_guard lock(CodeLock);
    const auto it = ShaderCode.find(pShader);
    if (it == ShaderCode.end())
        return;

    char szName[48];
    snprintf(szName, sizeof(szName), "%s_%p.dxbc", szKind, pShader);
    if (FILE* f = _wfopen((CaptureDir / szName).c_str(), L"wb"))
    {
        fwrite(it->second.data(), 1, it->second.size(), f);
        fclose(f);
    }
}

static void LogDraw(ID3D10Device* pDevice, const char* szKind, uint32_t nCount, uint32_t nInstances)
{
    ID3D10RenderTargetView* pTargetView = nullptr;
    ID3D10DepthStencilView* pDepthView = nullptr;
    ID3D10VertexShader* pVertex = nullptr;
    ID3D10PixelShader* pPixel = nullptr;
    pDevice->OMGetRenderTargets(1, &pTargetView, &pDepthView);
    pDevice->VSGetShader(&pVertex);
    pDevice->PSGetShader(&pPixel);
    SaveCode("vs", pVertex);
    SaveCode("ps", pPixel);

    ID3D10Resource* pTarget = nullptr;
    if (pTargetView)
        pTargetView->GetResource(&pTarget);

    StepTarget(pDevice, pTarget);

    D3D10_PRIMITIVE_TOPOLOGY eTopology = D3D10_PRIMITIVE_TOPOLOGY_UNDEFINED;
    pDevice->IAGetPrimitiveTopology(&eTopology);

    fprintf(pLog, "%04u %s topology %u count %u instances %u rt %p ds %p vs %p ps %p", nIndex++, szKind, eTopology,
            nCount, nInstances, static_cast<void*>(pTarget), static_cast<void*>(pDepthView),
            static_cast<void*>(pVertex), static_cast<void*>(pPixel));

    ID3D10ShaderResourceView* pViews[8]{};
    pDevice->PSGetShaderResources(0, 8, pViews);
    for (UINT i = 0; i < 8; i++)
    {
        ID3D10Resource* pResource = nullptr;
        if (pViews[i])
            pViews[i]->GetResource(&pResource);
        if (pResource)
            fprintf(pLog, " t%u %p", i, static_cast<void*>(pResource));
        SafeRelease(pResource);
        SafeRelease(pViews[i]);
    }
    LogOutputStates(pDevice, pTarget);
    LogPixelConstants(pDevice);
    LogCascadeConstants(pDevice);
    LogSliceConstants(pDevice);
    fputc('\n', pLog);

    SafeRelease(pTarget);
    SafeRelease(pPixel);
    SafeRelease(pVertex);
    SafeRelease(pDepthView);
    SafeRelease(pTargetView);
}

// ID3D10Device vtable slots.
static constexpr size_t nDrawIndexedSlot = 8;
static constexpr size_t nDrawSlot = 9;
static constexpr size_t nDrawIndexedInstancedSlot = 14;
static constexpr size_t nDrawInstancedSlot = 15;
static constexpr size_t nClearRenderTargetViewSlot = 35;
static constexpr size_t nCreateVertexShaderSlot = 79;
static constexpr size_t nCreatePixelShaderSlot = 82;

static SafetyHookInline DrawIndexedHook{};
static SafetyHookInline DrawHook{};
static SafetyHookInline DrawIndexedInstancedHook{};
static SafetyHookInline DrawInstancedHook{};
static SafetyHookInline ClearRenderTargetViewHook{};
static SafetyHookInline CreateVertexShaderHook{};
static SafetyHookInline CreatePixelShaderHook{};

// Hooked after the shadow filter's, so this sees the game's own bytecode.
static HRESULT STDMETHODCALLTYPE CreateVertexShader(ID3D10Device* pDevice, const void* pCode, SIZE_T nSize,
                                                   ID3D10VertexShader** ppShader)
{
    const auto hr = CreateVertexShaderHook.stdcall<HRESULT>(pDevice, pCode, nSize, ppShader);
    if (SUCCEEDED(hr) && ppShader && *ppShader)
        RememberCode(*ppShader, pCode, nSize);
    return hr;
}

static HRESULT STDMETHODCALLTYPE CreatePixelShader(ID3D10Device* pDevice, const void* pCode, SIZE_T nSize,
                                                  ID3D10PixelShader** ppShader)
{
    const auto hr = CreatePixelShaderHook.stdcall<HRESULT>(pDevice, pCode, nSize, ppShader);
    if (SUCCEEDED(hr) && ppShader && *ppShader)
        RememberCode(*ppShader, pCode, nSize);
    return hr;
}

static void __stdcall DrawIndexed(ID3D10Device* pDevice, UINT nCount, UINT nStart, INT nBase)
{
    if (Capturing())
        LogDraw(pDevice, "draw indexed", nCount, 1);
    DrawIndexedHook.stdcall<void>(pDevice, nCount, nStart, nBase);
}

static void __stdcall Draw(ID3D10Device* pDevice, UINT nCount, UINT nStart)
{
    if (Capturing())
        LogDraw(pDevice, "draw", nCount, 1);
    DrawHook.stdcall<void>(pDevice, nCount, nStart);
}

static void __stdcall DrawIndexedInstanced(ID3D10Device* pDevice, UINT nCount, UINT nInstances, UINT nStart,
                                           INT nBase, UINT nStartInstance)
{
    if (Capturing())
        LogDraw(pDevice, "draw indexed instanced", nCount, nInstances);
    DrawIndexedInstancedHook.stdcall<void>(pDevice, nCount, nInstances, nStart, nBase, nStartInstance);
}

static void __stdcall DrawInstanced(ID3D10Device* pDevice, UINT nCount, UINT nInstances, UINT nStart,
                                    UINT nStartInstance)
{
    if (Capturing())
        LogDraw(pDevice, "draw instanced", nCount, nInstances);
    DrawInstancedHook.stdcall<void>(pDevice, nCount, nInstances, nStart, nStartInstance);
}

static void __stdcall ClearRenderTargetView(ID3D10Device* pDevice, ID3D10RenderTargetView* pView, const FLOAT* pColor)
{
    if (Capturing())
    {
        ID3D10Resource* pResource = nullptr;
        if (pView)
            pView->GetResource(&pResource);
        fprintf(pLog, "%04u clear rt %p color %.3f %.3f %.3f %.3f\n", nIndex++, static_cast<void*>(pResource),
                pColor[0], pColor[1], pColor[2], pColor[3]);
        SafeRelease(pResource);
    }
    ClearRenderTargetViewHook.stdcall<void>(pDevice, pView, pColor);
}

static void Install(ID3D10Device* pDevice)
{
    auto** ppVTable = *reinterpret_cast<void***>(pDevice);
    DrawIndexedHook = safetyhook::create_inline(ppVTable[nDrawIndexedSlot], DrawIndexed);
    DrawHook = safetyhook::create_inline(ppVTable[nDrawSlot], Draw);
    DrawIndexedInstancedHook = safetyhook::create_inline(ppVTable[nDrawIndexedInstancedSlot], DrawIndexedInstanced);
    DrawInstancedHook = safetyhook::create_inline(ppVTable[nDrawInstancedSlot], DrawInstanced);
    ClearRenderTargetViewHook = safetyhook::create_inline(ppVTable[nClearRenderTargetViewSlot], ClearRenderTargetView);
    CreateVertexShaderHook = safetyhook::create_inline(ppVTable[nCreateVertexShaderSlot], CreateVertexShader);
    CreatePixelShaderHook = safetyhook::create_inline(ppVTable[nCreatePixelShaderSlot], CreatePixelShader);
}

static void FrameEnd(ID3D10Device* pDevice, IDXGISwapChain* pSwapChain)
{
    static bool bInstalled = false;
    if (!std::exchange(bInstalled, true))
        Install(pDevice);

    if (!UpdateCapture())
        return;

    StepTarget(pDevice, nullptr);

    // Fetched fresh: a held reference to buffer zero fails the next ResizeBuffers.
    ID3D10Texture2D* pBackBuffer = nullptr;
    if (pSwapChain
        && SUCCEEDED(pSwapChain->GetBuffer(0, __uuidof(ID3D10Texture2D), reinterpret_cast<void**>(&pBackBuffer))))
    {
        SaveResource(pDevice, pBackBuffer, "final");
        pBackBuffer->Release();
    }
    Stop();
}

}

// After the gamma pass and the settings panel, so a capture starts on a clean frame boundary.
static constexpr int nAfterPanelPriority = 1000;

class FrameCapture
{
public:
    FrameCapture()
    {
        JackalFix::onDuniaInitEvent() += []()
        {
            ApplyAndWatch([]() { nCaptureKey = ParseKeyName(JackalFixSettings.GetString(PREF_DEBUGCAPTUREKEY)); });
        };

        JackalFix::onFrameEndDX9Event().add([](void* pDevice)
        {
            if (pDevice)
                dx9::FrameEnd(static_cast<IDirect3DDevice9*>(pDevice));
        }, nAfterPanelPriority);

        JackalFix::onFrameEndDX10Event().add([](void* pDevice, void* pSwapChain)
        {
            if (pDevice)
                dx10::FrameEnd(static_cast<ID3D10Device*>(pDevice), static_cast<IDXGISwapChain*>(pSwapChain));
        }, nAfterPanelPriority);

        // A held D3D9 target outliving Reset would fail it.
        JackalFix::onDeviceResetEvent() += []()
        {
            SafeRelease(dx9::pLastTarget);
            Stop();
        };
    }
} FrameCapture;
