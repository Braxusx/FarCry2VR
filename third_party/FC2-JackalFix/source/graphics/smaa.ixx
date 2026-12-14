/* SMAA over the finished frame, HUD included: edges from luma, blend weights from
   the reference area and search lookups, then the frame blended. Ahead of Console Gamma, which grades
   the anti aliased frame. */

module;

#include <common.hxx>
#include <atomic>
#include <cstring>
#include <string>
#include <vector>
#include <d3d9.h>
#include <d3d10.h>
#include <d3dcompiler.h>
#include <Textures/AreaTex.h>
#include <Textures/SearchTex.h>

export module smaa;

import common;
import settings;

template<typename T>
static void SafeRelease(T*& ptr)
{
    if (ptr) { ptr->Release(); ptr = nullptr; }
}

static std::atomic<bool> bSmaa{ false };

// Ultra's threshold and corner rounding with High's search steps.
static constexpr const char* szConfig = R"(
#define SMAA_THRESHOLD 0.05
#define SMAA_MAX_SEARCH_STEPS 16
#define SMAA_MAX_SEARCH_STEPS_DIAG 8
#define SMAA_CORNER_ROUNDING 25
#ifdef SM4
cbuffer Metrics : register(b0) { float4 SmaaMetrics; };
SamplerState LinearSampler : register(s0);
SamplerState PointSampler : register(s1);
#define SMAA_CUSTOM_SL
#define SMAATexture2D(tex) Texture2D tex
#define SMAATexturePass2D(tex) tex
#define SMAASampleLevelZero(tex, coord) tex.SampleLevel(LinearSampler, coord, 0)
#define SMAASampleLevelZeroPoint(tex, coord) tex.SampleLevel(PointSampler, coord, 0)
#define SMAASampleLevelZeroOffset(tex, coord, offset) tex.SampleLevel(LinearSampler, coord, 0, offset)
#define SMAASample(tex, coord) tex.Sample(LinearSampler, coord)
#define SMAASamplePoint(tex, coord) tex.Sample(PointSampler, coord)
#define SMAASampleOffset(tex, coord, offset) tex.Sample(LinearSampler, coord, offset)
#define SMAA_FLATTEN [flatten]
#define SMAA_BRANCH [branch]
#else
float4 SmaaMetrics : register(c0);
float4 SmaaHalfPixel : register(c1);
#define SMAA_HLSL_3
#endif
#define SMAA_RT_METRICS SmaaMetrics
)";

// After the reference shader: one vertex and one pixel entry per pass.
static constexpr const char* szPasses = R"(
#ifdef SM4
Texture2D Tex0 : register(t0);
Texture2D Tex1 : register(t1);
Texture2D Tex2 : register(t2);
#define VS_INPUT uint id : SV_VertexID
#define CORNER float2((id << 1) & 2, id & 2)
#define HALF_PIXEL float2(0.0, 0.0)
#define CLIP_POSITION SV_Position
#define PS_POSITION float4 pos : SV_Position,
#define TARGET SV_Target
#else
sampler2D Tex0 : register(s0);
sampler2D Tex1 : register(s1);
sampler2D Tex2 : register(s2);
#define VS_INPUT float2 corner : POSITION
#define CORNER corner
#define HALF_PIXEL SmaaHalfPixel.xy
#define CLIP_POSITION POSITION
#define PS_POSITION
#define TARGET COLOR0
#endif

float4 ClipPosition(float2 uv)
{
    return float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0) + HALF_PIXEL, 0.0, 1.0);
}

void EdgesVS(VS_INPUT, out float4 pos : CLIP_POSITION, out float2 uv : TEXCOORD0, out float4 offset[3] : TEXCOORD1)
{
    uv = CORNER;
    pos = ClipPosition(uv);
    SMAAEdgeDetectionVS(uv, offset);
}

void WeightsVS(VS_INPUT, out float4 pos : CLIP_POSITION, out float2 uv : TEXCOORD0, out float2 pixel : TEXCOORD1,
               out float4 offset[3] : TEXCOORD2)
{
    uv = CORNER;
    pos = ClipPosition(uv);
    SMAABlendingWeightCalculationVS(uv, pixel, offset);
}

void BlendVS(VS_INPUT, out float4 pos : CLIP_POSITION, out float2 uv : TEXCOORD0, out float4 offset : TEXCOORD1)
{
    uv = CORNER;
    pos = ClipPosition(uv);
    SMAANeighborhoodBlendingVS(uv, offset);
}

float4 EdgesPS(PS_POSITION float2 uv : TEXCOORD0, float4 offset[3] : TEXCOORD1) : TARGET
{
    return float4(SMAALumaEdgeDetectionPS(uv, offset, Tex0), 0.0, 0.0);
}

float4 WeightsPS(PS_POSITION float2 uv : TEXCOORD0, float2 pixel : TEXCOORD1, float4 offset[3] : TEXCOORD2) : TARGET
{
    return SMAABlendingWeightCalculationPS(uv, pixel, offset, Tex0, Tex1, Tex2, float4(0.0, 0.0, 0.0, 0.0));
}

float4 BlendPS(PS_POSITION float2 uv : TEXCOORD0, float4 offset : TEXCOORD1) : TARGET
{
    return SMAANeighborhoodBlendingPS(uv, offset, Tex0, Tex1);
}
)";

enum Pass : uint32_t
{
    PASS_EDGES,
    PASS_WEIGHTS,
    PASS_BLEND,
    PASS_COUNT,
};

static constexpr const char* VertexEntries[PASS_COUNT] = { "EdgesVS", "WeightsVS", "BlendVS" };
static constexpr const char* PixelEntries[PASS_COUNT] = { "EdgesPS", "WeightsPS", "BlendPS" };

struct Lookup
{
    UINT nWidth;
    UINT nHeight;
    UINT nPitch;
    const unsigned char* pBytes;
};

static const Lookup AreaLookup{ AREATEX_WIDTH, AREATEX_HEIGHT, AREATEX_PITCH, areaTexBytes };
static const Lookup SearchLookup{ SEARCHTEX_WIDTH, SEARCHTEX_HEIGHT, SEARCHTEX_PITCH, searchTexBytes };

// The reference SMAA.hlsl, built in from external/smaa by Versioninfo.rc.
static const std::string& ShaderSource()
{
    static const auto source = []() -> std::string
    {
        HMODULE hModule = nullptr;
        const auto nFlags = GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT;
        GetModuleHandleExW(nFlags, reinterpret_cast<LPCWSTR>(&bSmaa), &hModule);

        auto hInfo = FindResourceW(hModule, L"SMAA_HLSL", RT_RCDATA);
        auto hData = hInfo ? LoadResource(hModule, hInfo) : nullptr;
        auto* pText = hData ? static_cast<const char*>(LockResource(hData)) : nullptr;
        if (!pText)
            return {};

        return std::string(szConfig) + std::string(pText, SizeofResource(hModule, hInfo)) + szPasses;
    }();
    return source;
}

// System d3dcompiler_47, as the volumetrics.
static pD3DCompile Compiler()
{
    static auto pCompile = []() -> pD3DCompile
    {
        auto hModule = LoadLibraryW(L"d3dcompiler_47.dll");
        if (!hModule)
            hModule = LoadLibraryW(L"d3dcompiler_43.dll");
        return hModule ? reinterpret_cast<pD3DCompile>(GetProcAddress(hModule, "D3DCompile")) : nullptr;
    }();
    return pCompile;
}

static bool Compile(const char* szEntry, const char* szProfile, std::initializer_list<const char*> defines,
                    std::vector<uint8_t>& vCode)
{
    auto pCompile = Compiler();
    const auto& source = ShaderSource();
    if (!pCompile || source.empty())
        return false;

    std::vector<D3D_SHADER_MACRO> vMacros;
    for (auto* szName : defines)
        vMacros.push_back({ szName, "1" });
    vMacros.push_back({ nullptr, nullptr });

    ID3DBlob* pCode = nullptr;
    ID3DBlob* pErrors = nullptr;
    const auto hr = pCompile(source.data(), source.size(), "smaa", vMacros.data(), nullptr,
                             szEntry, szProfile, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &pCode, &pErrors);

    if (SUCCEEDED(hr) && pCode)
    {
        const auto* pStart = static_cast<const uint8_t*>(pCode->GetBufferPointer());
        vCode.assign(pStart, pStart + pCode->GetBufferSize());
    }

    SafeRelease(pErrors);
    SafeRelease(pCode);
    return !vCode.empty();
}

// Direct3D 9

namespace dx9
{

struct Target
{
    IDirect3DTexture9* pTex = nullptr;
    IDirect3DSurface9* pSurf = nullptr;
    D3DSURFACE_DESC Desc{};

    void Release()
    {
        SafeRelease(pSurf);
        SafeRelease(pTex);
        Desc = {};
    }

    bool Ensure(IDirect3DDevice9* pDevice, const D3DSURFACE_DESC& size, D3DFORMAT eFormat)
    {
        if (pSurf && Desc.Width == size.Width && Desc.Height == size.Height && Desc.Format == eFormat)
            return true;

        Release();
        if (FAILED(pDevice->CreateTexture(size.Width, size.Height, 1, D3DUSAGE_RENDERTARGET, eFormat,
                                          D3DPOOL_DEFAULT, &pTex, nullptr))
            || FAILED(pTex->GetSurfaceLevel(0, &pSurf)))
        {
            Release();
            return false;
        }

        pSurf->GetDesc(&Desc);
        return true;
    }
};

struct Input
{
    IDirect3DTexture9* pTexture;
    D3DTEXTUREFILTERTYPE eFilter;
};

static IDirect3DDevice9* pOwner = nullptr;
static IDirect3DVertexShader9* pVertexShaders[PASS_COUNT]{};
static IDirect3DPixelShader9* pPixelShaders[PASS_COUNT]{};
static IDirect3DTexture9* pArea = nullptr;
static IDirect3DTexture9* pSearch = nullptr;
static Target Frame;
static Target Edges;
static Target Weights;
static IDirect3DStateBlock9* pStateBlock = nullptr;
static bool bSetupFailed = false;

// D3DPOOL_DEFAULT, so gone before every Reset.
static void ReleaseTargets()
{
    Frame.Release();
    Edges.Release();
    Weights.Release();
    SafeRelease(pStateBlock);
}

static void ReleaseAll()
{
    ReleaseTargets();
    SafeRelease(pSearch);
    SafeRelease(pArea);
    for (auto*& pShader : pPixelShaders)
        SafeRelease(pShader);
    for (auto*& pShader : pVertexShaders)
        SafeRelease(pShader);
}

// Area is two channels, so A8L8 with SMAA_HLSL_3 reading it as .ra; search is L8.
static bool CreateLookup(IDirect3DDevice9* pDevice, const Lookup& lookup, D3DFORMAT eFormat, IDirect3DTexture9*& pOut)
{
    if (FAILED(pDevice->CreateTexture(lookup.nWidth, lookup.nHeight, 1, 0, eFormat, D3DPOOL_MANAGED, &pOut, nullptr)))
        return false;

    D3DLOCKED_RECT rect{};
    if (FAILED(pOut->LockRect(0, &rect, nullptr, 0)))
    {
        SafeRelease(pOut);
        return false;
    }

    auto* pRows = static_cast<uint8_t*>(rect.pBits);
    for (UINT y = 0; y < lookup.nHeight; y++)
        std::memcpy(pRows + y * rect.Pitch, lookup.pBytes + y * lookup.nPitch, lookup.nPitch);

    pOut->UnlockRect(0);
    return true;
}

static bool CreateShaders(IDirect3DDevice9* pDevice)
{
    for (uint32_t i = 0; i < PASS_COUNT; i++)
    {
        std::vector<uint8_t> vVertex;
        std::vector<uint8_t> vPixel;
        if (!Compile(VertexEntries[i], "vs_3_0", {}, vVertex) || !Compile(PixelEntries[i], "ps_3_0", {}, vPixel)
            || FAILED(pDevice->CreateVertexShader(reinterpret_cast<const DWORD*>(vVertex.data()), &pVertexShaders[i]))
            || FAILED(pDevice->CreatePixelShader(reinterpret_cast<const DWORD*>(vPixel.data()), &pPixelShaders[i])))
            return false;
    }
    return true;
}

static bool EnsureSetup(IDirect3DDevice9* pDevice)
{
    if (pDevice != pOwner)
    {
        ReleaseAll();
        pOwner = pDevice;
        bSetupFailed = false;
    }

    if (pSearch || bSetupFailed)
        return pSearch != nullptr;

    bSetupFailed = !CreateShaders(pDevice)
        || !CreateLookup(pDevice, AreaLookup, D3DFMT_A8L8, pArea)
        || !CreateLookup(pDevice, SearchLookup, D3DFMT_L8, pSearch);
    return !bSetupFailed;
}

static void SetPassState(IDirect3DDevice9* pDevice)
{
    pDevice->SetDepthStencilSurface(nullptr);
    pDevice->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
    pDevice->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    pDevice->SetRenderState(D3DRS_STENCILENABLE, FALSE);
    pDevice->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    pDevice->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    pDevice->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    pDevice->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    pDevice->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID);
    pDevice->SetRenderState(D3DRS_FOGENABLE, FALSE);
    pDevice->SetRenderState(D3DRS_CLIPPLANEENABLE, 0);
    pDevice->SetRenderState(D3DRS_COLORWRITEENABLE, 0x0000000F);
    pDevice->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);

    for (DWORD i = 0; i < 3; i++)
    {
        pDevice->SetSamplerState(i, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
        pDevice->SetSamplerState(i, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
        pDevice->SetSamplerState(i, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
        pDevice->SetSamplerState(i, D3DSAMP_SRGBTEXTURE, FALSE);
    }

    pDevice->SetFVF(D3DFVF_XYZ);
}

static void Draw(IDirect3DDevice9* pDevice, Pass ePass, IDirect3DSurface9* pTarget,
                 std::initializer_list<Input> inputs)
{
    pDevice->SetRenderTarget(0, pTarget);

    DWORD nStage = 0;
    for (const auto& input : inputs)
    {
        pDevice->SetTexture(nStage, input.pTexture);
        pDevice->SetSamplerState(nStage, D3DSAMP_MINFILTER, input.eFilter);
        pDevice->SetSamplerState(nStage, D3DSAMP_MAGFILTER, input.eFilter);
        nStage++;
    }

    pDevice->SetVertexShader(pVertexShaders[ePass]);
    pDevice->SetPixelShader(pPixelShaders[ePass]);

    const float fTriangle[3][3] = { { 0.0f, 0.0f, 0.0f }, { 2.0f, 0.0f, 0.0f }, { 0.0f, 2.0f, 0.0f } };
    pDevice->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 1, fTriangle, sizeof(fTriangle[0]));
}

static void DrawPasses(IDirect3DDevice9* pDevice, IDirect3DSurface9* pBackBuffer, const D3DSURFACE_DESC& desc)
{
    const float fWidth = static_cast<float>(desc.Width);
    const float fHeight = static_cast<float>(desc.Height);

    // D3D9 samples texel corners; half a pixel moves the triangle onto centres.
    const float fConstants[2][4] =
    {
        { 1.0f / fWidth, 1.0f / fHeight, fWidth, fHeight },
        { -1.0f / fWidth, 1.0f / fHeight, 0.0f, 0.0f },
    };
    pDevice->SetVertexShaderConstantF(0, &fConstants[0][0], 2);
    pDevice->SetPixelShaderConstantF(0, &fConstants[0][0], 2);

    // Edge detection discards where there is no edge, so the edges start clear.
    pDevice->SetRenderTarget(0, Edges.pSurf);
    pDevice->Clear(0, nullptr, D3DCLEAR_TARGET, 0, 1.0f, 0);

    Draw(pDevice, PASS_EDGES, Edges.pSurf, { { Frame.pTex, D3DTEXF_POINT } });
    Draw(pDevice, PASS_WEIGHTS, Weights.pSurf,
         { { Edges.pTex, D3DTEXF_LINEAR }, { pArea, D3DTEXF_LINEAR }, { pSearch, D3DTEXF_POINT } });
    Draw(pDevice, PASS_BLEND, pBackBuffer, { { Frame.pTex, D3DTEXF_LINEAR }, { Weights.pTex, D3DTEXF_LINEAR } });

    for (DWORD i = 0; i < 3; i++)
        pDevice->SetTexture(i, nullptr);
}

static void Apply(IDirect3DDevice9* pDevice)
{
    if (!EnsureSetup(pDevice))
        return;

    IDirect3DSurface9* pBackBuffer = nullptr;
    if (FAILED(pDevice->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &pBackBuffer)) || !pBackBuffer)
        return;

    D3DSURFACE_DESC desc{};
    pBackBuffer->GetDesc(&desc);

    const bool bReady = Frame.Ensure(pDevice, desc, desc.Format)
        && Edges.Ensure(pDevice, desc, D3DFMT_A8R8G8B8)
        && Weights.Ensure(pDevice, desc, D3DFMT_A8R8G8B8)
        && (pStateBlock || SUCCEEDED(pDevice->CreateStateBlock(D3DSBT_ALL, &pStateBlock)))
        && SUCCEEDED(pDevice->StretchRect(pBackBuffer, nullptr, Frame.pSurf, nullptr, D3DTEXF_NONE));

    if (!bReady)
    {
        SafeRelease(pBackBuffer);
        return;
    }

    pStateBlock->Capture();

    // A state block does not cover render targets.
    IDirect3DSurface9* pOldTarget = nullptr;
    IDirect3DSurface9* pOldDepth = nullptr;
    pDevice->GetRenderTarget(0, &pOldTarget);
    pDevice->GetDepthStencilSurface(&pOldDepth);

    const bool bOpenedScene = SUCCEEDED(pDevice->BeginScene());
    SetPassState(pDevice);
    DrawPasses(pDevice, pBackBuffer, desc);
    if (bOpenedScene)
        pDevice->EndScene();

    // Before the state block: SetRenderTarget resets the viewport the block puts back.
    if (pOldTarget)
    {
        pDevice->SetRenderTarget(0, pOldTarget);
        pDevice->SetDepthStencilSurface(pOldDepth);
    }

    pStateBlock->Apply();

    SafeRelease(pOldDepth);
    SafeRelease(pOldTarget);
    SafeRelease(pBackBuffer);
}

}

// Direct3D 10

namespace dx10
{

struct Target
{
    ID3D10Texture2D* pTex = nullptr;
    ID3D10RenderTargetView* pRtv = nullptr;
    ID3D10ShaderResourceView* pSrv = nullptr;
    D3D10_TEXTURE2D_DESC Desc{};

    void Release()
    {
        SafeRelease(pSrv);
        SafeRelease(pRtv);
        SafeRelease(pTex);
        Desc = {};
    }

    // No render target view when bRenderTarget is false: the frame copy is only read.
    bool Ensure(ID3D10Device* pDevice, const D3D10_TEXTURE2D_DESC& size, DXGI_FORMAT eFormat, bool bRenderTarget)
    {
        if (pSrv && Desc.Width == size.Width && Desc.Height == size.Height && Desc.Format == eFormat)
            return true;

        Release();
        D3D10_TEXTURE2D_DESC desc{};
        desc.Width = size.Width;
        desc.Height = size.Height;
        desc.MipLevels = 1;
        desc.ArraySize = 1;
        desc.Format = eFormat;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D10_USAGE_DEFAULT;
        desc.BindFlags = D3D10_BIND_SHADER_RESOURCE | (bRenderTarget ? D3D10_BIND_RENDER_TARGET : 0);

        if (FAILED(pDevice->CreateTexture2D(&desc, nullptr, &pTex))
            || (bRenderTarget && FAILED(pDevice->CreateRenderTargetView(pTex, nullptr, &pRtv)))
            || FAILED(pDevice->CreateShaderResourceView(pTex, nullptr, &pSrv)))
        {
            Release();
            return false;
        }

        Desc = desc;
        return true;
    }
};

static ID3D10Device* pOwner = nullptr;
static ID3D10VertexShader* pVertexShaders[PASS_COUNT]{};
static ID3D10PixelShader* pPixelShaders[PASS_COUNT]{};
static ID3D10SamplerState* pLinear = nullptr;
static ID3D10SamplerState* pPoint = nullptr;
static ID3D10Buffer* pMetrics = nullptr;
static ID3D10Texture2D* pAreaTex = nullptr;
static ID3D10ShaderResourceView* pArea = nullptr;
static ID3D10Texture2D* pSearchTex = nullptr;
static ID3D10ShaderResourceView* pSearch = nullptr;
static Target Frame;
static Target Edges;
static Target Weights;
static bool bSetupFailed = false;

static void ReleaseAll()
{
    Frame.Release();
    Edges.Release();
    Weights.Release();
    SafeRelease(pSearch);
    SafeRelease(pSearchTex);
    SafeRelease(pArea);
    SafeRelease(pAreaTex);
    SafeRelease(pMetrics);
    SafeRelease(pPoint);
    SafeRelease(pLinear);
    for (auto*& pShader : pPixelShaders)
        SafeRelease(pShader);
    for (auto*& pShader : pVertexShaders)
        SafeRelease(pShader);
}

static bool CreateLookup(ID3D10Device* pDevice, const Lookup& lookup, DXGI_FORMAT eFormat, ID3D10Texture2D*& pTex,
                         ID3D10ShaderResourceView*& pView)
{
    D3D10_TEXTURE2D_DESC desc{};
    desc.Width = lookup.nWidth;
    desc.Height = lookup.nHeight;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = eFormat;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D10_USAGE_IMMUTABLE;
    desc.BindFlags = D3D10_BIND_SHADER_RESOURCE;

    const D3D10_SUBRESOURCE_DATA data{ lookup.pBytes, lookup.nPitch, 0 };
    return SUCCEEDED(pDevice->CreateTexture2D(&desc, &data, &pTex))
        && SUCCEEDED(pDevice->CreateShaderResourceView(pTex, nullptr, &pView));
}

static bool CreateShaders(ID3D10Device* pDevice)
{
    for (uint32_t i = 0; i < PASS_COUNT; i++)
    {
        std::vector<uint8_t> vVertex;
        std::vector<uint8_t> vPixel;
        if (!Compile(VertexEntries[i], "vs_4_0", { "SM4" }, vVertex)
            || !Compile(PixelEntries[i], "ps_4_0", { "SM4" }, vPixel)
            || FAILED(pDevice->CreateVertexShader(vVertex.data(), vVertex.size(), &pVertexShaders[i]))
            || FAILED(pDevice->CreatePixelShader(vPixel.data(), vPixel.size(), &pPixelShaders[i])))
            return false;
    }
    return true;
}

static bool CreateFixedStates(ID3D10Device* pDevice)
{
    D3D10_SAMPLER_DESC sampler{};
    sampler.Filter = D3D10_FILTER_MIN_MAG_LINEAR_MIP_POINT;
    sampler.AddressU = D3D10_TEXTURE_ADDRESS_CLAMP;
    sampler.AddressV = D3D10_TEXTURE_ADDRESS_CLAMP;
    sampler.AddressW = D3D10_TEXTURE_ADDRESS_CLAMP;
    sampler.MaxLOD = D3D10_FLOAT32_MAX;
    D3D10_SAMPLER_DESC point = sampler;
    point.Filter = D3D10_FILTER_MIN_MAG_MIP_POINT;

    D3D10_BUFFER_DESC buffer{};
    buffer.ByteWidth = 4 * sizeof(float);
    buffer.Usage = D3D10_USAGE_DEFAULT;
    buffer.BindFlags = D3D10_BIND_CONSTANT_BUFFER;

    return SUCCEEDED(pDevice->CreateSamplerState(&sampler, &pLinear))
        && SUCCEEDED(pDevice->CreateSamplerState(&point, &pPoint))
        && SUCCEEDED(pDevice->CreateBuffer(&buffer, nullptr, &pMetrics));
}

static bool EnsureSetup(ID3D10Device* pDevice)
{
    if (pDevice != pOwner)
    {
        ReleaseAll();
        pOwner = pDevice;
        bSetupFailed = false;
    }

    if (pMetrics || bSetupFailed)
        return pMetrics != nullptr;

    bSetupFailed = !CreateShaders(pDevice)
        || !CreateLookup(pDevice, AreaLookup, DXGI_FORMAT_R8G8_UNORM, pAreaTex, pArea)
        || !CreateLookup(pDevice, SearchLookup, DXGI_FORMAT_R8_UNORM, pSearchTex, pSearch)
        || !CreateFixedStates(pDevice);
    if (bSetupFailed)
        ReleaseAll();
    return !bSetupFailed;
}

static void SetPassState(ID3D10Device* pDevice, const D3D10_TEXTURE2D_DESC& desc)
{
    D3D10_VIEWPORT viewport{};
    viewport.Width = desc.Width;
    viewport.Height = desc.Height;
    viewport.MaxDepth = 1.0f;
    pDevice->RSSetViewports(1, &viewport);

    // Defaults; the engine's state shadow puts its own back after Present, as for Console Gamma.
    const float fBlend[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    pDevice->OMSetBlendState(nullptr, fBlend, 0xFFFFFFFF);
    pDevice->OMSetDepthStencilState(nullptr, 0);
    pDevice->RSSetState(nullptr);

    ID3D10Buffer* pNullBuffer = nullptr;
    UINT nZero = 0;
    pDevice->IASetInputLayout(nullptr);
    pDevice->IASetVertexBuffers(0, 1, &pNullBuffer, &nZero, &nZero);
    pDevice->IASetIndexBuffer(nullptr, DXGI_FORMAT_UNKNOWN, 0);
    pDevice->IASetPrimitiveTopology(D3D10_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    pDevice->GSSetShader(nullptr);

    const float fMetrics[4] =
    {
        1.0f / static_cast<float>(desc.Width), 1.0f / static_cast<float>(desc.Height),
        static_cast<float>(desc.Width), static_cast<float>(desc.Height),
    };
    pDevice->UpdateSubresource(pMetrics, 0, nullptr, fMetrics, 0, 0);
    pDevice->VSSetConstantBuffers(0, 1, &pMetrics);
    pDevice->PSSetConstantBuffers(0, 1, &pMetrics);

    ID3D10SamplerState* pSamplers[2] = { pLinear, pPoint };
    pDevice->PSSetSamplers(0, 2, pSamplers);
}

static void Draw(ID3D10Device* pDevice, Pass ePass, ID3D10RenderTargetView* pTarget,
                 std::initializer_list<ID3D10ShaderResourceView*> inputs)
{
    // Unbound first, so no input is still bound as the target.
    ID3D10ShaderResourceView* pNone[3]{};
    pDevice->PSSetShaderResources(0, 3, pNone);
    pDevice->OMSetRenderTargets(1, &pTarget, nullptr);
    pDevice->PSSetShaderResources(0, static_cast<UINT>(inputs.size()), inputs.begin());
    pDevice->VSSetShader(pVertexShaders[ePass]);
    pDevice->PSSetShader(pPixelShaders[ePass]);
    pDevice->Draw(3, 0);
}

static void DrawPasses(ID3D10Device* pDevice, ID3D10RenderTargetView* pBackBuffer)
{
    // Edge detection discards where there is no edge, so the edges start clear.
    const float fClear[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    pDevice->ClearRenderTargetView(Edges.pRtv, fClear);

    Draw(pDevice, PASS_EDGES, Edges.pRtv, { Frame.pSrv });
    Draw(pDevice, PASS_WEIGHTS, Weights.pRtv, { Edges.pSrv, pArea, pSearch });
    Draw(pDevice, PASS_BLEND, pBackBuffer, { Frame.pSrv, Weights.pSrv });

    // The shadow skips a null that is already its next value, so these are cleared by hand.
    ID3D10ShaderResourceView* pNoViews[3]{};
    ID3D10SamplerState* pNoSamplers[2]{};
    ID3D10Buffer* pNoBuffer = nullptr;
    pDevice->PSSetShaderResources(0, 3, pNoViews);
    pDevice->PSSetSamplers(0, 2, pNoSamplers);
    pDevice->VSSetConstantBuffers(0, 1, &pNoBuffer);
    pDevice->PSSetConstantBuffers(0, 1, &pNoBuffer);
}

static bool EnsureTargets(ID3D10Device* pDevice, const D3D10_TEXTURE2D_DESC& desc)
{
    return Frame.Ensure(pDevice, desc, desc.Format, false)
        && Edges.Ensure(pDevice, desc, DXGI_FORMAT_R8G8_UNORM, true)
        && Weights.Ensure(pDevice, desc, DXGI_FORMAT_R8G8B8A8_UNORM, true);
}

static void Apply(ID3D10Device* pDevice, IDXGISwapChain* pSwapChain)
{
    if (!pSwapChain || !EnsureSetup(pDevice))
        return;

    // Fetched fresh: a held reference to buffer zero fails the next ResizeBuffers.
    ID3D10Texture2D* pBackBuffer = nullptr;
    auto hr = pSwapChain->GetBuffer(0, __uuidof(ID3D10Texture2D), reinterpret_cast<void**>(&pBackBuffer));
    if (FAILED(hr) || !pBackBuffer)
        return;

    D3D10_TEXTURE2D_DESC desc{};
    pBackBuffer->GetDesc(&desc);

    ID3D10RenderTargetView* pTargetView = nullptr;
    if (!EnsureTargets(pDevice, desc) || FAILED(pDevice->CreateRenderTargetView(pBackBuffer, nullptr, &pTargetView)))
    {
        SafeRelease(pBackBuffer);
        return;
    }

    pDevice->CopyResource(Frame.pTex, pBackBuffer);
    SetPassState(pDevice, desc);
    DrawPasses(pDevice, pTargetView);

    SafeRelease(pTargetView);
    SafeRelease(pBackBuffer);
}

}

// Ahead of Console Gamma's 50.
static constexpr int nBeforeGammaPriority = 40;

class Smaa
{
public:
    Smaa()
    {
        JackalFix::onDuniaInitEvent() += []()
        {
            BindBool(bSmaa, PREF_SMAA);
        };

        JackalFix::onFrameEndDX9Event().add([](void* pDevice)
        {
            if (pDevice && bSmaa.load(std::memory_order_relaxed))
                dx9::Apply(static_cast<IDirect3DDevice9*>(pDevice));
        }, nBeforeGammaPriority);

        JackalFix::onFrameEndDX10Event().add([](void* pDevice, void* pSwapChain)
        {
            if (pDevice && bSmaa.load(std::memory_order_relaxed))
                dx10::Apply(static_cast<ID3D10Device*>(pDevice), static_cast<IDXGISwapChain*>(pSwapChain));
        }, nBeforeGammaPriority);

        JackalFix::onDeviceResetEvent() += []()
        {
            dx9::ReleaseTargets();
        };
    }
} Smaa;
