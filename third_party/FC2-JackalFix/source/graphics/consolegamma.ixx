/* The Xbox 360 display path, as the Far Cry 2 default.xex builds it (0x82C53D38): every ramp entry
   is read as sRGB and encoded with the BT.709 curve an HD set expects, so the console's picture sits
   darker than the PC's. Applied to the finished frame here, before Present. */

module;

#include <common.hxx>
#include <atomic>
#include <cstring>
#include <vector>
#include <d3d9.h>
#include <d3d10.h>
#include <d3dcompiler.h>

export module consolegamma;

import common;
import settings;

template<typename T>
static void SafeRelease(T*& ptr)
{
    if (ptr) { ptr->Release(); ptr = nullptr; }
}

static std::atomic<bool> bConsoleGamma{ true };

// Constants as the xex holds them at 0x820DB170..0x820DB1E0.
static constexpr const char* szShaders = R"(
float3 DisplayCurve(float3 x)
{
    float3 lin = x > 0.04045 ? pow((x + 0.055) / 1.055, 2.4) : x / 12.92;
    return lin >= 0.018 ? 1.099 * pow(lin, 0.45) - 0.099 : 4.5 * lin;
}

float3 SrgbEncode(float3 lin)
{
    return lin > 0.0031308 ? 1.055 * pow(lin, 1.0 / 2.4) - 0.055 : 12.92 * lin;
}

float3 SrgbDecode(float3 x)
{
    return x > 0.04045 ? pow((x + 0.055) / 1.055, 2.4) : x / 12.92;
}

#ifdef SM4
Texture2D Frame : register(t0);
SamplerState Point : register(s0);

void GammaVS(uint id : SV_VertexID, out float4 pos : SV_POSITION, out float2 uv : TEXCOORD0)
{
    uv = float2((id << 1) & 2, id & 2);
    pos = float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}

float4 GammaPS(float4 pos : SV_POSITION, float2 uv : TEXCOORD0) : SV_Target
{
    float3 c = Frame.Sample(Point, uv).rgb;
#ifdef SRGB_VIEWS
    // The views decode and encode, so the curve runs on the encoded value in between.
    return float4(SrgbDecode(DisplayCurve(SrgbEncode(c))), 1.0);
#else
    return float4(DisplayCurve(c), 1.0);
#endif
}
#else
sampler Frame : register(s0);

float4 GammaPS(float2 uv : TEXCOORD0) : COLOR0
{
    return float4(DisplayCurve(tex2D(Frame, uv).rgb), 1.0);
}
#endif
)";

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
    if (!pCompile)
        return false;

    std::vector<D3D_SHADER_MACRO> vMacros;
    for (auto* szName : defines)
        vMacros.push_back({ szName, "1" });
    vMacros.push_back({ nullptr, nullptr });

    ID3DBlob* pCode = nullptr;
    ID3DBlob* pErrors = nullptr;
    const auto hr = pCompile(szShaders, strlen(szShaders), "consolegamma", vMacros.data(), nullptr,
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

struct ScreenVertex { float x, y, z, rhw, u, v; };

static IDirect3DDevice9* pOwner = nullptr;
static IDirect3DPixelShader9* pShader = nullptr;
static IDirect3DTexture9* pCopy = nullptr;
static IDirect3DSurface9* pCopySurface = nullptr;
static D3DSURFACE_DESC CopyDesc{};
static IDirect3DStateBlock9* pStateBlock = nullptr;
static bool bSetupFailed = false;

// D3DPOOL_DEFAULT, so gone before every Reset.
static void ReleaseTargets()
{
    SafeRelease(pCopySurface);
    SafeRelease(pCopy);
    SafeRelease(pStateBlock);
    CopyDesc = {};
}

static bool EnsureShader(IDirect3DDevice9* pDevice)
{
    if (pDevice != pOwner)
    {
        ReleaseTargets();
        SafeRelease(pShader);
        pOwner = pDevice;
        bSetupFailed = false;
    }

    if (pShader || bSetupFailed)
        return pShader != nullptr;

    std::vector<uint8_t> vCode;
    bSetupFailed = !Compile("GammaPS", "ps_2_0", {}, vCode)
        || FAILED(pDevice->CreatePixelShader(reinterpret_cast<const DWORD*>(vCode.data()), &pShader));
    return !bSetupFailed;
}

static bool EnsureCopy(IDirect3DDevice9* pDevice, const D3DSURFACE_DESC& desc)
{
    if (pCopySurface && CopyDesc.Width == desc.Width && CopyDesc.Height == desc.Height
        && CopyDesc.Format == desc.Format)
        return true;

    SafeRelease(pCopySurface);
    SafeRelease(pCopy);

    if (FAILED(pDevice->CreateTexture(desc.Width, desc.Height, 1, D3DUSAGE_RENDERTARGET, desc.Format,
                                      D3DPOOL_DEFAULT, &pCopy, nullptr))
        || FAILED(pCopy->GetSurfaceLevel(0, &pCopySurface)))
    {
        SafeRelease(pCopy);
        return false;
    }

    CopyDesc = desc;
    return true;
}

static void SetPassState(IDirect3DDevice9* pDevice)
{
    pDevice->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
    pDevice->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    pDevice->SetRenderState(D3DRS_STENCILENABLE, FALSE);
    pDevice->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    pDevice->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    pDevice->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    pDevice->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    pDevice->SetRenderState(D3DRS_FOGENABLE, FALSE);
    pDevice->SetRenderState(D3DRS_COLORWRITEENABLE, 0x0000000F);
    pDevice->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
    pDevice->SetRenderState(D3DRS_WRAP0, 0);

    pDevice->SetTexture(0, pCopy);
    pDevice->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_POINT);
    pDevice->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
    pDevice->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
    pDevice->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    pDevice->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
    pDevice->SetSamplerState(0, D3DSAMP_SRGBTEXTURE, FALSE);

    pDevice->SetVertexShader(nullptr);
    pDevice->SetFVF(D3DFVF_XYZRHW | D3DFVF_TEX1);
    pDevice->SetPixelShader(pShader);
}

static void Apply(IDirect3DDevice9* pDevice)
{
    if (!EnsureShader(pDevice))
        return;

    IDirect3DSurface9* pBackBuffer = nullptr;
    if (FAILED(pDevice->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &pBackBuffer)) || !pBackBuffer)
        return;

    D3DSURFACE_DESC desc{};
    pBackBuffer->GetDesc(&desc);

    const bool bReady = EnsureCopy(pDevice, desc)
        && (pStateBlock || SUCCEEDED(pDevice->CreateStateBlock(D3DSBT_ALL, &pStateBlock)))
        && SUCCEEDED(pDevice->StretchRect(pBackBuffer, nullptr, pCopySurface, nullptr, D3DTEXF_NONE));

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

    pDevice->SetDepthStencilSurface(nullptr);
    pDevice->SetRenderTarget(0, pBackBuffer);
    const D3DVIEWPORT9 viewport = { 0, 0, desc.Width, desc.Height, 0.0f, 1.0f };
    pDevice->SetViewport(&viewport);
    SetPassState(pDevice);

    // Half pixel texel centre offset.
    const float fRight = static_cast<float>(desc.Width) - 0.5f;
    const float fBottom = static_cast<float>(desc.Height) - 0.5f;
    const ScreenVertex verts[4] =
    {
        { -0.5f,  -0.5f,   0.0f, 1.0f, 0.0f, 0.0f },
        { fRight, -0.5f,   0.0f, 1.0f, 1.0f, 0.0f },
        { -0.5f,  fBottom, 0.0f, 1.0f, 0.0f, 1.0f },
        { fRight, fBottom, 0.0f, 1.0f, 1.0f, 1.0f },
    };
    pDevice->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, verts, sizeof(ScreenVertex));
    pDevice->SetTexture(0, nullptr);

    if (bOpenedScene)
        pDevice->EndScene();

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

static ID3D10Device* pOwner = nullptr;
static ID3D10VertexShader* pVertexShader = nullptr;
static ID3D10PixelShader* pShader = nullptr;
static ID3D10PixelShader* pSrgbShader = nullptr;
static ID3D10SamplerState* pPoint = nullptr;
static ID3D10Texture2D* pCopy = nullptr;
static ID3D10ShaderResourceView* pCopyView = nullptr;
static D3D10_TEXTURE2D_DESC CopyDesc{};
static bool bSetupFailed = false;

static void ReleaseAll()
{
    SafeRelease(pCopyView);
    SafeRelease(pCopy);
    SafeRelease(pPoint);
    SafeRelease(pSrgbShader);
    SafeRelease(pShader);
    SafeRelease(pVertexShader);
    CopyDesc = {};
}

static bool CreatePixelShader(ID3D10Device* pDevice, std::initializer_list<const char*> defines,
                              ID3D10PixelShader*& pOut)
{
    std::vector<uint8_t> vCode;
    return Compile("GammaPS", "ps_4_0", defines, vCode)
        && SUCCEEDED(pDevice->CreatePixelShader(vCode.data(), vCode.size(), &pOut));
}

static bool EnsureSetup(ID3D10Device* pDevice)
{
    if (pDevice != pOwner)
    {
        ReleaseAll();
        pOwner = pDevice;
        bSetupFailed = false;
    }

    if (pPoint || bSetupFailed)
        return pPoint != nullptr;

    bSetupFailed = true;

    std::vector<uint8_t> vCode;
    if (!Compile("GammaVS", "vs_4_0", { "SM4" }, vCode)
        || FAILED(pDevice->CreateVertexShader(vCode.data(), vCode.size(), &pVertexShader))
        || !CreatePixelShader(pDevice, { "SM4" }, pShader)
        || !CreatePixelShader(pDevice, { "SM4", "SRGB_VIEWS" }, pSrgbShader))
        return false;

    D3D10_SAMPLER_DESC sampler{};
    sampler.Filter = D3D10_FILTER_MIN_MAG_MIP_POINT;
    sampler.AddressU = D3D10_TEXTURE_ADDRESS_CLAMP;
    sampler.AddressV = D3D10_TEXTURE_ADDRESS_CLAMP;
    sampler.AddressW = D3D10_TEXTURE_ADDRESS_CLAMP;
    sampler.MaxLOD = D3D10_FLOAT32_MAX;
    if (FAILED(pDevice->CreateSamplerState(&sampler, &pPoint)))
        return false;

    bSetupFailed = false;
    return true;
}

static bool EnsureCopy(ID3D10Device* pDevice, const D3D10_TEXTURE2D_DESC& source)
{
    if (pCopyView && CopyDesc.Width == source.Width && CopyDesc.Height == source.Height
        && CopyDesc.Format == source.Format)
        return true;

    SafeRelease(pCopyView);
    SafeRelease(pCopy);

    D3D10_TEXTURE2D_DESC desc{};
    desc.Width = source.Width;
    desc.Height = source.Height;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = source.Format;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D10_USAGE_DEFAULT;
    desc.BindFlags = D3D10_BIND_SHADER_RESOURCE;

    if (FAILED(pDevice->CreateTexture2D(&desc, nullptr, &pCopy))
        || FAILED(pDevice->CreateShaderResourceView(pCopy, nullptr, &pCopyView)))
    {
        SafeRelease(pCopy);
        return false;
    }

    CopyDesc = desc;
    return true;
}

static bool IsSrgb(DXGI_FORMAT eFormat)
{
    return eFormat == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB || eFormat == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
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
    if (!EnsureCopy(pDevice, desc) || FAILED(pDevice->CreateRenderTargetView(pBackBuffer, nullptr, &pTargetView)))
    {
        SafeRelease(pBackBuffer);
        return;
    }

    if (desc.SampleDesc.Count > 1)
        pDevice->ResolveSubresource(pCopy, 0, pBackBuffer, 0, desc.Format);
    else
        pDevice->CopyResource(pCopy, pBackBuffer);

    pDevice->OMSetRenderTargets(1, &pTargetView, nullptr);

    D3D10_VIEWPORT viewport{};
    viewport.Width = desc.Width;
    viewport.Height = desc.Height;
    viewport.MaxDepth = 1.0f;
    pDevice->RSSetViewports(1, &viewport);

    // Defaults; the engine's state shadow puts its own back after Present, as for the resolve.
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

    pDevice->VSSetShader(pVertexShader);
    pDevice->GSSetShader(nullptr);
    pDevice->PSSetShader(IsSrgb(desc.Format) ? pSrgbShader : pShader);
    pDevice->PSSetShaderResources(0, 1, &pCopyView);
    pDevice->PSSetSamplers(0, 1, &pPoint);

    pDevice->Draw(3, 0);

    // The shadow skips a null that is already its next value, so these are cleared by hand.
    ID3D10ShaderResourceView* pNullView = nullptr;
    ID3D10SamplerState* pNullSampler = nullptr;
    pDevice->PSSetShaderResources(0, 1, &pNullView);
    pDevice->PSSetSamplers(0, 1, &pNullSampler);

    SafeRelease(pTargetView);
    SafeRelease(pBackBuffer);
}

}

// Ahead of the settings panel, so the panel is drawn as is.
static constexpr int nBeforePanelPriority = 50;

class ConsoleGamma
{
public:
    ConsoleGamma()
    {
        JackalFix::onDuniaInitEvent() += []()
        {
            BindBool(bConsoleGamma, PREF_CONSOLEGAMMA);
        };

        JackalFix::onFrameEndDX9Event().add([](void* pDevice)
        {
            if (pDevice && bConsoleGamma.load(std::memory_order_relaxed))
                dx9::Apply(static_cast<IDirect3DDevice9*>(pDevice));
        }, nBeforePanelPriority);

        JackalFix::onFrameEndDX10Event().add([](void* pDevice, void* pSwapChain)
        {
            if (pDevice && bConsoleGamma.load(std::memory_order_relaxed))
                dx10::Apply(static_cast<ID3D10Device*>(pDevice), static_cast<IDXGISwapChain*>(pSwapChain));
        }, nBeforePanelPriority);

        JackalFix::onDeviceResetEvent() += []()
        {
            dx9::ReleaseTargets();
        };
    }
} ConsoleGamma;
