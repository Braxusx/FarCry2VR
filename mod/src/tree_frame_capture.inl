#if defined(FC2VR_TREE_FRAME_CAPTURE)
namespace tree_frame_capture {
using Microsoft::WRL::ComPtr;
constexpr unsigned Tile = 384;
constexpr unsigned TilesAcross = 8;
constexpr unsigned TilesPerPage = TilesAcross * TilesAcross;
constexpr unsigned MaxPages = 80;
constexpr unsigned MaxDraws = 12000;
constexpr GUID ShaderCode = {0x1e74a949,0x8864,0x49d5,{0xaf,0x01,0x78,0x3e,0x38,0x8a,0x79,0xca}};

struct Target {
    ComPtr<ID3D10Texture2D> resource;
    UINT subresource = 0;
    std::vector<uint8_t> previous;
    UINT previousX = 0, previousY = 0;
};
struct Page {
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
    unsigned used = 0;
    ComPtr<ID3D10Texture2D> atlas;
};
struct Sample {
    unsigned page, tile, target, draw;
    bool before;
    UINT x, y;
};
struct DepthTarget {
    ComPtr<ID3D10DepthStencilView> view;
    ComPtr<ID3D10Texture2D> source, copy;
    ComPtr<ID3D10ShaderResourceView> srv;
    unsigned subresource = 0, target = 0;
    bool cleared = false;
};
struct State {
    std::string directory;
    FILE* manifest = nullptr;
    unsigned draws = 0, dropped = 0, changes = 0;
    UINT width = 0, height = 0;
    unsigned lastDepth = 0, depthSamples = 0, probes = 0;
    bool toolsAttempted = false;
    ComPtr<ID3D10StateBlock> pipeline;
    ComPtr<ID3D10VertexShader> depthVs;
    ComPtr<ID3D10PixelShader> depthPs;
    ComPtr<ID3D10Buffer> origin;
    ComPtr<ID3D10RasterizerState> tileRaster;
    ComPtr<ID3D10DepthStencilState> disabledDepth;
    ComPtr<ID3D10RenderTargetView> depthTile, replayTile;
    unsigned replayTested = 0, replayNoDepth = 0, replayUnrestricted = 0;
    std::vector<DepthTarget> depths;
    std::vector<bool> trunkShaders;
    float centerX = .5f, centerY = .5f;
    std::vector<Target> targets;
    std::vector<Page> pages;
    std::vector<Sample> samples;
    std::vector<ComPtr<ID3D10DeviceChild>> shaders;
};
static State state;
static std::atomic<bool> active{false};
static bool armed = false;
static thread_local bool inDraw = false;
static thread_local bool diagnosticDraw = false;
static std::mutex captureLock;

static void Register(ID3D10DeviceChild* shader, const void* code, SIZE_T size) {
    if (shader && code && size >= 32 && size <= 262144)
        shader->SetPrivateData(ShaderCode, static_cast<UINT>(size), code);
}

static unsigned Shader(ID3D10DeviceChild* shader) {
    if (!shader) return 0;
    for (unsigned i = 0; i < state.shaders.size(); ++i)
        if (state.shaders[i].Get() == shader) return i + 1;
    state.shaders.emplace_back(shader);
    const unsigned id = static_cast<unsigned>(state.shaders.size());
    state.trunkShaders.push_back(false);
    UINT size = 0;
    shader->GetPrivateData(ShaderCode, &size, nullptr);
    if (size && size <= 262144) {
        std::vector<uint8_t> code(size);
        if (SUCCEEDED(shader->GetPrivateData(ShaderCode, &size, code.data()))) {
            constexpr char trunk[] = "RealtreeTrunk";
            constexpr char diffuse[] = "DiffuseTexture1";
            const auto has = [&](const char* name, size_t length) {
                return std::search(code.begin(), code.end(), name, name + length) != code.end();
            };
            state.trunkShaders.back() = has(trunk, sizeof trunk) && has(diffuse, sizeof diffuse);
            const auto path = state.directory + "\\shader-" + std::to_string(id) + ".dxbc";
            if (FILE* file = fopen(path.c_str(), "wb")) {
                fwrite(code.data(), 1, size, file);
                fclose(file);
            }
        }
    }
    return id;
}

static unsigned PixelBytes(DXGI_FORMAT format) {
    switch (format) {
    case DXGI_FORMAT_R16G16B16A16_FLOAT:
    case DXGI_FORMAT_R16G16B16A16_TYPELESS:
    case DXGI_FORMAT_R16G16B16A16_UNORM: return 8;
    case DXGI_FORMAT_R32G32B32A32_FLOAT:
    case DXGI_FORMAT_R32G32B32A32_TYPELESS: return 16;
    case DXGI_FORMAT_R8G8B8A8_UNORM:
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
    case DXGI_FORMAT_R8G8B8A8_TYPELESS:
    case DXGI_FORMAT_B8G8R8A8_UNORM:
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
    case DXGI_FORMAT_B8G8R8A8_TYPELESS:
    case DXGI_FORMAT_R10G10B10A2_UNORM:
    case DXGI_FORMAT_R10G10B10A2_TYPELESS:
    case DXGI_FORMAT_R11G11B10_FLOAT:
    case DXGI_FORMAT_R32_FLOAT:
    case DXGI_FORMAT_R32_TYPELESS: return 4;
    default: return 0;
    }
}

static void CopyTile(ID3D10Device* device, unsigned target, DXGI_FORMAT format,
                     const D3D10_BOX& box, unsigned draw, bool before, UINT x, UINT y) {
    unsigned index = 0;
    for (; index < state.pages.size(); ++index) {
        const auto& page = state.pages[index];
        if (page.format == format && page.used < TilesPerPage) break;
    }
    if (index == state.pages.size()) {
        if (index >= MaxPages) { ++state.dropped; return; }
        D3D10_TEXTURE2D_DESC desc{};
        desc.Width = desc.Height = TilesAcross * Tile;
        desc.MipLevels = desc.ArraySize = 1;
        desc.Format = format;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D10_USAGE_DEFAULT;
        Page page;
        page.format = format;
        if (FAILED(device->CreateTexture2D(&desc, nullptr, page.atlas.GetAddressOf()))) {
            ++state.dropped;
            return;
        }
        state.pages.push_back(std::move(page));
    }
    auto& page = state.pages[index];
    const auto& source = state.targets[target];
    const unsigned tile = page.used++;
    device->CopySubresourceRegion(page.atlas.Get(), 0, (tile % TilesAcross) * Tile,
                                  (tile / TilesAcross) * Tile, 0, source.resource.Get(), source.subresource, &box);
    state.samples.push_back({index, tile, target, draw, before, x, y});
}

static unsigned AddTarget(ID3D10Texture2D* texture, UINT mip, DXGI_FORMAT viewFormat,
                          UINT width, UINT height, const char* role) {
    const unsigned id = static_cast<unsigned>(state.targets.size());
    state.targets.push_back({ComPtr<ID3D10Texture2D>(texture), mip, {}});
    D3D10_TEXTURE2D_DESC desc{};
    texture->GetDesc(&desc);
    fprintf(state.manifest, "target %u %ux%u format=%u viewformat=%u mip=%u role=%s\n",
            id, width, height, unsigned(desc.Format), unsigned(viewFormat), mip, role);
    return id;
}

static bool MakeTarget(ID3D10Device* d, UINT width, UINT height, DXGI_FORMAT format,
                       ComPtr<ID3D10Texture2D>& texture, ComPtr<ID3D10RenderTargetView>& rtv) {
    D3D10_TEXTURE2D_DESC desc{};
    desc.Width = width;
    desc.Height = height;
    desc.ArraySize = desc.MipLevels = desc.SampleDesc.Count = 1;
    desc.Format = format;
    desc.BindFlags = D3D10_BIND_RENDER_TARGET;
    return SUCCEEDED(d->CreateTexture2D(&desc, nullptr, texture.GetAddressOf()))
        && SUCCEEDED(d->CreateRenderTargetView(texture.Get(), nullptr, rtv.GetAddressOf()));
}

static bool PrepareTools(ID3D10Device* d) {
    if (state.toolsAttempted) return bool(state.pipeline);
    state.toolsAttempted = true;
    static const char hlsl[] = R"(
Texture2D<float> depth : register(t0);
cbuffer Region : register(b0) { int2 origin; };
float4 vs(uint id : SV_VertexID) : SV_Position {
    float2 uv = float2((id << 1) & 2, id & 2);
    return float4(uv * float2(2, -2) + float2(-1, 1), 0, 1);
}
float ps(float4 p : SV_Position) : SV_Target {
    return depth.Load(int3(int2(p.xy) + origin, 0));
}
)";
    using Compile = HRESULT (WINAPI*)(const void*, SIZE_T, const char*, const void*, void*,
                                      const char*, const char*, UINT, UINT, ID3D10Blob**, ID3D10Blob**);
    using CreateBlock = HRESULT (WINAPI*)(ID3D10Device*, D3D10_STATE_BLOCK_MASK*, ID3D10StateBlock**);
    using EnableAll = HRESULT (WINAPI*)(D3D10_STATE_BLOCK_MASK*);
    static HMODULE compiler = LoadLibraryW(L"d3dcompiler_47.dll");
    static HMODULE runtime = LoadLibraryW(L"d3d10.dll");
    const auto compile = compiler ? reinterpret_cast<Compile>(GetProcAddress(compiler, "D3DCompile")) : nullptr;
    const auto createBlock = runtime ? reinterpret_cast<CreateBlock>(GetProcAddress(runtime, "D3D10CreateStateBlock")) : nullptr;
    const auto enableAll = runtime ? reinterpret_cast<EnableAll>(GetProcAddress(runtime, "D3D10StateBlockMaskEnableAll")) : nullptr;
    ComPtr<ID3D10Blob> vs, ps;
    auto compileShader = [&](const char* entry, const char* profile, ComPtr<ID3D10Blob>& blob) {
        ComPtr<ID3D10Blob> errors;
        const HRESULT hr = compile(hlsl, sizeof hlsl - 1, "fc2vr_tree_depth", nullptr, nullptr, entry,
                                   profile, 0, 0, blob.GetAddressOf(), errors.GetAddressOf());
        if (errors) fprintf(state.manifest, "depth-shader %s %s\n", entry,
                            static_cast<const char*>(errors->GetBufferPointer()));
        return SUCCEEDED(hr);
    };
    D3D10_STATE_BLOCK_MASK mask{};
    D3D10_RASTERIZER_DESC raster{};
    raster.FillMode = D3D10_FILL_SOLID;
    raster.CullMode = D3D10_CULL_NONE;
    raster.DepthClipEnable = TRUE;
    D3D10_DEPTH_STENCIL_DESC disabled{};
    disabled.DepthFunc = D3D10_COMPARISON_ALWAYS;
    disabled.FrontFace = disabled.BackFace = {D3D10_STENCIL_OP_KEEP, D3D10_STENCIL_OP_KEEP,
                                             D3D10_STENCIL_OP_KEEP, D3D10_COMPARISON_ALWAYS};
    D3D10_BUFFER_DESC constants{};
    constants.ByteWidth = 16;
    constants.BindFlags = D3D10_BIND_CONSTANT_BUFFER;
    ComPtr<ID3D10Texture2D> depth, replay;
    if (!compile || !createBlock || !enableAll ||
        !compileShader("vs", "vs_4_0", vs) || !compileShader("ps", "ps_4_0", ps) ||
        FAILED(d->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), state.depthVs.GetAddressOf())) ||
        FAILED(d->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), state.depthPs.GetAddressOf())) ||
        FAILED(d->CreateDepthStencilState(&disabled, state.disabledDepth.GetAddressOf())) ||
        FAILED(d->CreateRasterizerState(&raster, state.tileRaster.GetAddressOf())) ||
        FAILED(d->CreateBuffer(&constants, nullptr, state.origin.GetAddressOf())) ||
        !MakeTarget(d, Tile, Tile, DXGI_FORMAT_R32_FLOAT, depth, state.depthTile) ||
        !MakeTarget(d, state.width, state.height, DXGI_FORMAT_R8G8B8A8_UNORM, replay, state.replayTile) ||
        FAILED(enableAll(&mask)) || FAILED(createBlock(d, &mask, state.pipeline.GetAddressOf()))) {
        state.pipeline.Reset();
        fprintf(state.manifest, "depth-unavailable diagnostic pipeline setup failed\n");
        return false;
    }
    // Replays share scratch storage, with separate histories for each test.
    state.replayTested = AddTarget(replay.Get(), 0, DXGI_FORMAT_R8G8B8A8_UNORM, state.width, state.height, "trunk-tested");
    state.replayNoDepth = AddTarget(replay.Get(), 0, DXGI_FORMAT_R8G8B8A8_UNORM, state.width, state.height, "trunk-no-depth");
    state.replayUnrestricted = AddTarget(replay.Get(), 0, DXGI_FORMAT_R8G8B8A8_UNORM, state.width, state.height, "trunk-no-tests");
    return true;
}

static unsigned FindDepth(ID3D10Device* d, ID3D10DepthStencilView* view) {
    if (!view) return 0;
    for (unsigned i = 0; i < state.depths.size(); ++i)
        if (state.depths[i].view.Get() == view) return i + 1;
    state.depths.emplace_back();
    auto& entry = state.depths.back();
    entry.view = view;
    const unsigned id = static_cast<unsigned>(state.depths.size());
    ComPtr<ID3D10Resource> resource;
    view->GetResource(resource.GetAddressOf());
    if (FAILED(resource.As(&entry.source))) return id;
    D3D10_DEPTH_STENCIL_VIEW_DESC dv{};
    D3D10_TEXTURE2D_DESC texture{};
    view->GetDesc(&dv);
    entry.source->GetDesc(&texture);
    fprintf(state.manifest, "depth %u %ux%u format=%u viewformat=%u samples=%u bind=%x\n",
            id, texture.Width, texture.Height, unsigned(texture.Format), unsigned(dv.Format),
            texture.SampleDesc.Count, texture.BindFlags);
    if (dv.ViewDimension != D3D10_DSV_DIMENSION_TEXTURE2D || texture.SampleDesc.Count != 1 ||
        std::max(1u, texture.Width >> dv.Texture2D.MipSlice) != state.width ||
        std::max(1u, texture.Height >> dv.Texture2D.MipSlice) != state.height || !PrepareTools(d)) return id;
    entry.subresource = dv.Texture2D.MipSlice;
    DXGI_FORMAT family, readable;
    switch (dv.Format) {
    case DXGI_FORMAT_D16_UNORM: family = DXGI_FORMAT_R16_TYPELESS; readable = DXGI_FORMAT_R16_UNORM; break;
    case DXGI_FORMAT_D24_UNORM_S8_UINT: family = DXGI_FORMAT_R24G8_TYPELESS; readable = DXGI_FORMAT_R24_UNORM_X8_TYPELESS; break;
    case DXGI_FORMAT_D32_FLOAT: family = DXGI_FORMAT_R32_TYPELESS; readable = DXGI_FORMAT_R32_FLOAT; break;
    case DXGI_FORMAT_D32_FLOAT_S8X24_UINT: family = DXGI_FORMAT_R32G8X24_TYPELESS; readable = DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS; break;
    default:
        fprintf(state.manifest, "depth-unavailable id=%u unsupported view format\n", id);
        return id;
    }
    D3D10_SHADER_RESOURCE_VIEW_DESC srv{};
    srv.Format = readable;
    srv.ViewDimension = D3D10_SRV_DIMENSION_TEXTURE2D;
    srv.Texture2D.MipLevels = 1;
    srv.Texture2D.MostDetailedMip = entry.subresource;
    if (texture.Format == family && (texture.BindFlags & D3D10_BIND_SHADER_RESOURCE))
        d->CreateShaderResourceView(entry.source.Get(), &srv, entry.srv.GetAddressOf());
    if (!entry.srv) {
        // Match the existing DLSS depth-copy path. Copy the entire subresource
        // before sampling, since a native depth resource cannot supply a tile copy.
        texture.Width = state.width;
        texture.Height = state.height;
        texture.Format = family;
        texture.MipLevels = texture.ArraySize = 1;
        texture.Usage = D3D10_USAGE_DEFAULT;
        texture.BindFlags = D3D10_BIND_SHADER_RESOURCE;
        texture.CPUAccessFlags = texture.MiscFlags = 0;
        srv.Texture2D.MostDetailedMip = 0;
        if (FAILED(d->CreateTexture2D(&texture, nullptr, entry.copy.GetAddressOf())) ||
            FAILED(d->CreateShaderResourceView(entry.copy.Get(), &srv, entry.srv.GetAddressOf()))) {
            fprintf(state.manifest, "depth-unavailable id=%u compatible SRV creation failed\n", id);
            return id;
        }
    }
    ComPtr<ID3D10Resource> tile;
    ComPtr<ID3D10Texture2D> tileTexture;
    state.depthTile->GetResource(tile.GetAddressOf());
    tile.As(&tileTexture);
    entry.target = AddTarget(tileTexture.Get(), 0, DXGI_FORMAT_R32_FLOAT, Tile, Tile, "hardware-depth");
    fprintf(state.manifest, "depth-source id=%u target=%u access=%s\n",
            id, entry.target, entry.copy ? "copy" : "direct");
    return id;
}

static void NoteDepthClear(ID3D10Device* d, ID3D10DepthStencilView* view, UINT flags,
                           FLOAT value, UINT8 stencil) {
    if (inDraw || !active.load(std::memory_order_relaxed)) return;
    std::lock_guard<std::mutex> lock(captureLock);
    if (!active.load(std::memory_order_relaxed)) return;
    const unsigned id = FindDepth(d, view);
    if (!id || !state.depths[id - 1].srv) return;
    fprintf(state.manifest, "depth-clear after-draw=%u depth=%u flags=%u value=%.9g stencil=%u\n",
            state.draws, id, flags, double(value), unsigned(stencil));
    state.depths[id - 1].cleared = true;
}

class PipelineScope {
    LONG skip = g_drawSkipFlag;
    bool saved;
public:
    PipelineScope() : saved(SUCCEEDED(state.pipeline->Capture())) { if (saved) diagnosticDraw = true; }
    ~PipelineScope() {
        if (!saved) return;
        state.pipeline->Apply();
        state.pipeline->ReleaseAllDeviceObjects();
        diagnosticDraw = false;
        g_drawSkipFlag = skip;
    }
    explicit operator bool() const { return saved; }
};

static void SaveDepth(ID3D10Device* d, unsigned id, const D3D10_BOX& region, unsigned draw, bool before) {
    const auto& entry = state.depths[id - 1];
    if (!entry.srv) return;
    PipelineScope pipeline;
    if (!pipeline) { ++state.dropped; return; }
    auto* rtv = state.depthTile.Get();
    d->OMSetRenderTargets(1, &rtv, nullptr);
    if (entry.copy)
        d->CopySubresourceRegion(entry.copy.Get(), 0, 0, 0, 0, entry.source.Get(), entry.subresource, nullptr);
    auto* srv = entry.srv.Get();
    auto* cb = state.origin.Get();
    const UINT origin[] = {region.left, region.top, 0, 0};
    d->UpdateSubresource(cb, 0, nullptr, origin, 0, 0);
    d->PSSetShaderResources(0, 1, &srv);
    d->PSSetConstantBuffers(0, 1, &cb);
    d->VSSetShader(state.depthVs.Get());
    d->GSSetShader(nullptr);
    d->PSSetShader(state.depthPs.Get());
    d->SetPredication(nullptr, FALSE);
    d->SOSetTargets(0, nullptr, nullptr);
    d->IASetInputLayout(nullptr);
    d->IASetPrimitiveTopology(D3D10_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    d->OMSetDepthStencilState(state.disabledDepth.Get(), 0);
    d->OMSetBlendState(nullptr, nullptr, ~0u);
    d->RSSetState(state.tileRaster.Get());
    D3D10_VIEWPORT vp{0, 0, Tile, Tile, 0, 1};
    d->RSSetViewports(1, &vp);
    d->Draw(3, 0);
    srv = nullptr;
    d->PSSetShaderResources(0, 1, &srv);
    CopyTile(d, entry.target, DXGI_FORMAT_R32_FLOAT, {0, 0, 0, Tile, Tile, 1}, draw, before,
             region.left, region.top);
    ++state.depthSamples;
}

class Draw {
    ID3D10Device* device = nullptr;
    unsigned target = 0, draw = 0, depth = 0, stencilRef = 0;
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
    D3D10_BOX box{}, depthBox{};
    D3D10_DEPTH_STENCIL_DESC tests{};
    ComPtr<ID3D10DepthStencilView> dsv;
    std::unique_lock<std::mutex> lock;
    bool color = false, writeDepth = false, trunk = false;
public:
    Draw(ID3D10Device* d, const char* kind, unsigned count, unsigned instances) {
        if (inDraw || !active.load(std::memory_order_relaxed)) return;
        lock = std::unique_lock<std::mutex>(captureLock);
        if (!active.load(std::memory_order_relaxed)) return;
        inDraw = true;
        device = d;
        if (state.draws >= MaxDraws) { ++state.dropped; return; }
        draw = ++state.draws;

        D3D10_VIEWPORT vp{};
        UINT num = 1;
        d->RSGetViewports(&num, &vp);
        if (num != 1 || vp.Width < Tile || vp.Height < Tile) return;
        const auto region = [&](UINT width, UINT height) {
            const auto x = std::clamp(vp.TopLeftX + int(vp.Width * state.centerX) - int(Tile / 2), 0, int(width - Tile));
            const auto y = std::clamp(vp.TopLeftY + int(vp.Height * state.centerY) - int(Tile / 2), 0, int(height - Tile));
            return D3D10_BOX{UINT(x), UINT(y), 0, UINT(x) + Tile, UINT(y) + Tile, 1};
        };
        ComPtr<ID3D10RenderTargetView> rt;
        d->OMGetRenderTargets(1, rt.GetAddressOf(), dsv.GetAddressOf());
        depth = FindDepth(d, dsv.Get());
        const bool eyeDepth = depth && state.depths[depth - 1].srv;
        if (rt) {
            D3D10_RENDER_TARGET_VIEW_DESC view{};
            rt->GetDesc(&view);
            ComPtr<ID3D10Resource> resource;
            ComPtr<ID3D10Texture2D> texture;
            rt->GetResource(resource.GetAddressOf());
            if (view.ViewDimension == D3D10_RTV_DIMENSION_TEXTURE2D && SUCCEEDED(resource.As(&texture))) {
                D3D10_TEXTURE2D_DESC desc{};
                texture->GetDesc(&desc);
                const auto mip = view.Texture2D.MipSlice;
                const auto width = std::max(1u, desc.Width >> mip), height = std::max(1u, desc.Height >> mip);
                if (desc.SampleDesc.Count == 1 && width >= Tile && height >= Tile && PixelBytes(desc.Format)) {
                    color = true;
                    format = desc.Format;
                    box = region(width, height);
                    for (; target < state.targets.size(); ++target) {
                        const auto& entry = state.targets[target];
                        if (entry.resource.Get() == texture.Get() && entry.subresource == mip) break;
                    }
                    if (target == state.targets.size()) {
                        target = AddTarget(texture.Get(), mip, view.Format, width, height, "scene-color");
                        CopyTile(d, target, format, box, draw, true, box.left, box.top);
                    }
                }
            }
        }
        if (!color && !eyeDepth) { state.lastDepth = depth; return; }
        ComPtr<ID3D10DepthStencilState> ds;
        ComPtr<ID3D10VertexShader> vs;
        ComPtr<ID3D10PixelShader> ps;
        ComPtr<ID3D10BlendState> blend;
        d->OMGetDepthStencilState(ds.GetAddressOf(), &stencilRef);
        d->VSGetShader(vs.GetAddressOf());
        d->PSGetShader(ps.GetAddressOf());
        d->OMGetBlendState(blend.GetAddressOf(), nullptr, nullptr);
        tests.DepthEnable = TRUE;
        tests.DepthWriteMask = D3D10_DEPTH_WRITE_MASK_ALL;
        tests.DepthFunc = D3D10_COMPARISON_LESS;
        tests.StencilReadMask = tests.StencilWriteMask = 0xff;
        tests.FrontFace = tests.BackFace = {D3D10_STENCIL_OP_KEEP, D3D10_STENCIL_OP_KEEP,
                                          D3D10_STENCIL_OP_KEEP, D3D10_COMPARISON_ALWAYS};
        if (ds) ds->GetDesc(&tests);
        D3D10_BLEND_DESC op{};
        op.RenderTargetWriteMask[0] = D3D10_COLOR_WRITE_ENABLE_ALL;
        if (blend) blend->GetDesc(&op);
        const unsigned psid = Shader(ps.Get());
        trunk = eyeDepth && color && psid && state.trunkShaders[psid - 1];
        if (trunk) {
            ComPtr<ID3D10RasterizerState> raster;
            D3D10_RASTERIZER_DESC rd{};
            rd.CullMode = D3D10_CULL_BACK;
            rd.DepthClipEnable = TRUE;
            d->RSGetState(raster.GetAddressOf());
            if (raster) raster->GetDesc(&rd);
            ComPtr<ID3D10Predicate> predicate;
            BOOL predicateValue = FALSE;
            d->GetPredication(predicate.GetAddressOf(), &predicateValue);
            UINT sampleMask = 0;
            d->OMGetBlendState(nullptr, nullptr, &sampleMask);
            fprintf(state.manifest, "trunk-state draw=%u cull=%u scissor=%u depth-clip=%u bias=%d slope=%.8g clamp=%.8g predicated=%u predicate-value=%u sample-mask=%08x\n",
                    draw, unsigned(rd.CullMode), unsigned(rd.ScissorEnable), unsigned(rd.DepthClipEnable),
                    rd.DepthBias, rd.SlopeScaledDepthBias, rd.DepthBiasClamp, unsigned(bool(predicate)),
                    unsigned(predicateValue), sampleMask);
        }
        fprintf(state.manifest,
                "draw %u target=%d %s count=%u instances=%u vs=%u ps=%u blend=%u source=%u dest=%u operation=%u color-mask=%u depth=%u test=%u func=%u write=%u stencil=%u ref=%u stencil-read=%u stencil-write=%u front=%u,%u,%u,%u back=%u,%u,%u,%u viewport=%d,%d,%u,%u,%.8g,%.8g\n",
                draw, color ? int(target) : -1, kind, count, instances, Shader(vs.Get()), psid,
                unsigned(op.BlendEnable[0]), unsigned(op.SrcBlend), unsigned(op.DestBlend), unsigned(op.BlendOp),
                unsigned(op.RenderTargetWriteMask[0]), depth, unsigned(tests.DepthEnable),
                unsigned(tests.DepthFunc), unsigned(tests.DepthWriteMask), unsigned(tests.StencilEnable), stencilRef,
                unsigned(tests.StencilReadMask), unsigned(tests.StencilWriteMask),
                unsigned(tests.FrontFace.StencilFunc), unsigned(tests.FrontFace.StencilFailOp),
                unsigned(tests.FrontFace.StencilDepthFailOp), unsigned(tests.FrontFace.StencilPassOp),
                unsigned(tests.BackFace.StencilFunc), unsigned(tests.BackFace.StencilFailOp),
                unsigned(tests.BackFace.StencilDepthFailOp), unsigned(tests.BackFace.StencilPassOp),
                vp.TopLeftX, vp.TopLeftY, vp.Width, vp.Height, vp.MinDepth, vp.MaxDepth);
        if (eyeDepth) {
            depthBox = region(state.width, state.height);
            writeDepth = tests.DepthEnable && tests.DepthWriteMask == D3D10_DEPTH_WRITE_MASK_ALL;
            auto& entry = state.depths[depth - 1];
            if (state.lastDepth != depth || entry.cleared || trunk)
                SaveDepth(d, depth, depthBox, draw, true);
            entry.cleared = false;
        }
        state.lastDepth = depth;
    }

    template<class Replay>
    void Probe(Replay replay) {
        if (!trunk) return;
        PipelineScope pipeline;
        if (!pipeline) { ++state.dropped; return; }
        auto* rtv = state.replayTile.Get();
        D3D10_DEPTH_STENCIL_DESC readOnly = tests;
        readOnly.DepthWriteMask = D3D10_DEPTH_WRITE_MASK_ZERO;
        readOnly.StencilWriteMask = 0;
        device->SetPredication(nullptr, FALSE);
        device->SOSetTargets(0, nullptr, nullptr);
        device->OMSetBlendState(nullptr, nullptr, ~0u);
        device->OMSetRenderTargets(1, &rtv, dsv.Get());
        const auto run = [&](unsigned destination, const D3D10_DEPTH_STENCIL_DESC& desc) {
            ComPtr<ID3D10DepthStencilState> ds;
            if (FAILED(device->CreateDepthStencilState(&desc, ds.GetAddressOf()))) { ++state.dropped; return; }
            device->OMSetDepthStencilState(ds.Get(), stencilRef);
            const float clear[4]{};
            device->ClearRenderTargetView(rtv, clear);
            replay();
            CopyTile(device, destination, DXGI_FORMAT_R8G8B8A8_UNORM, depthBox, draw, false,
                     depthBox.left, depthBox.top);
            fprintf(state.manifest, "trunk-probe draw=%u target=%u\n", draw, destination);
            ++state.probes;
        };
        run(state.replayTested, readOnly);
        readOnly.DepthEnable = FALSE;
        run(state.replayNoDepth, readOnly);
        if (readOnly.StencilEnable) {
            readOnly.StencilEnable = FALSE;
            run(state.replayUnrestricted, readOnly);
        }
    }

    ~Draw() {
        if (!device) return;
        if (color) CopyTile(device, target, format, box, draw, false, box.left, box.top);
        if (writeDepth) SaveDepth(device, depth, depthBox, draw, false);
        inDraw = false;
    }
    Draw(const Draw&) = delete;
    Draw& operator=(const Draw&) = delete;
};

static void SaveSamples(ID3D10Device* device) {
    FILE* file = fopen((state.directory + "\\tiles.raw").c_str(), "wb");
    if (!file) { state.dropped += static_cast<unsigned>(state.samples.size()); return; }
    size_t cursor = 0;
    std::vector<uint8_t> bytes;
    // Map one atlas at a time. Pages for a given format fill in order, so the
    // sequence of samples within any one render target is preserved.
    for (unsigned i = 0; i < state.pages.size(); ++i) {
        auto& page = state.pages[i];
        D3D10_TEXTURE2D_DESC desc{};
        page.atlas->GetDesc(&desc);
        desc.Usage = D3D10_USAGE_STAGING;
        desc.CPUAccessFlags = D3D10_CPU_ACCESS_READ;
        ComPtr<ID3D10Texture2D> staging;
        if (FAILED(device->CreateTexture2D(&desc, nullptr, staging.GetAddressOf()))) {
            state.dropped += page.used;
            continue;
        }
        device->CopyResource(staging.Get(), page.atlas.Get());
        D3D10_MAPPED_TEXTURE2D mapping{};
        if (FAILED(staging->Map(0, D3D10_MAP_READ, 0, &mapping))) {
            state.dropped += page.used;
            continue;
        }
        const unsigned row = Tile * PixelBytes(page.format);
        bytes.resize(row * Tile);
        for (const auto& sample : state.samples) {
            if (sample.page != i) continue;
            const auto* origin = static_cast<const uint8_t*>(mapping.pData)
                + (sample.tile / TilesAcross) * Tile * mapping.RowPitch + (sample.tile % TilesAcross) * row;
            for (unsigned y = 0; y < Tile; ++y)
                memcpy(bytes.data() + y * row, origin + y * mapping.RowPitch, row);
            auto& target = state.targets[sample.target];
            if (target.previousX == sample.x && target.previousY == sample.y && target.previous == bytes) continue;
            target.previous = bytes;
            target.previousX = sample.x;
            target.previousY = sample.y;
            const auto written = fwrite(bytes.data(), 1, bytes.size(), file);
            fprintf(state.manifest, "tile draw=%u target=%u %s x=%u y=%u offset=%zu bytes=%zu\n",
                    sample.draw, sample.target, sample.before ? "before" : "after",
                    sample.x, sample.y, cursor, written);
            cursor += written;
            if (written == bytes.size()) ++state.changes;
            else ++state.dropped;
        }
        staging->Unmap(0);
        page.atlas.Reset();
    }
    fclose(file);
}

static void Arm() {
    if (!armed && !active.load()) {
        armed = true;
        LOG("tree frame capture: armed for next left eye");
    }
}

class Eye {
    ID3D10Device* device = nullptr;
public:
    Eye(int eye, ID3D10Device* d, const float tangents[4], UINT width, UINT height) {
        if (eye != 0 || !armed || !d) return;
        armed = false;
        const std::string root = std::string(g_dir) + "fc2vr_tree_captures";
        if (!CreateDirectoryA(root.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) {
            LOG("tree frame capture: could not create output folder");
            return;
        }
        SYSTEMTIME time{};
        GetLocalTime(&time);
        char stamp[80];
        snprintf(stamp, sizeof stamp, "%04u%02u%02u-%02u%02u%02u-%03u-f%u", time.wYear, time.wMonth,
                 time.wDay, time.wHour, time.wMinute, time.wSecond, time.wMilliseconds, g_frame);
        state.directory = root + "\\" + stamp;
        if (!CreateDirectoryA(state.directory.c_str(), nullptr)) return;
        state.manifest = fopen((state.directory + "\\frame.txt").c_str(), "w");
        if (!state.manifest) return;
        state.width = width;
        state.height = height;
        const float spanX = tangents[1] - tangents[0], spanY = tangents[3] - tangents[2];
        if (std::isfinite(spanX) && spanX > 0 && std::isfinite(tangents[0]))
            state.centerX = std::clamp(-tangents[0] / spanX, 0.f, 1.f);
        if (std::isfinite(spanY) && spanY > 0 && std::isfinite(tangents[3]))
            state.centerY = std::clamp(tangents[3] / spanY, 0.f, 1.f);
        fprintf(state.manifest, "frame=%u eye=0 tile=%u center=%.4f,%.4f layout=tightly-packed-little-endian depth-capture=1\n",
                g_frame, Tile, state.centerX, state.centerY);
        device = d;
        active.store(true);
    }
    ~Eye() {
        if (!device) return;
        std::lock_guard<std::mutex> lock(captureLock);
        active.store(false);
        SaveSamples(device);
        fprintf(state.manifest, "complete draws=%u targets=%zu changed-tiles=%u dropped=%u depth-samples=%u trunk-probes=%u\n",
                state.draws, state.targets.size(), state.changes, state.dropped, state.depthSamples, state.probes);
        fclose(state.manifest);
        LOG("tree frame capture: %u draws, %u changed tiles, %u dropped at %s",
            state.draws, state.changes, state.dropped, state.directory.c_str());
        ShowToast(state.changes ? "Tree frame capture saved" : "Tree frame capture was empty");
        state = {};
    }
    Eye(const Eye&) = delete;
    Eye& operator=(const Eye&) = delete;
};
}
#define FC2VR_TREE_FRAME_DRAW(device, kind, count, instances) tree_frame_capture::Draw treeFrameDraw(device, kind, count, instances)
#else
#define FC2VR_TREE_FRAME_DRAW(device, kind, count, instances) ((void)0)
#endif
