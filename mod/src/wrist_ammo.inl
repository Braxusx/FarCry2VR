// The counter belongs to the eye image so the final scene depth can cover
// individual digits with the hand, the gun, or nearby scenery.
namespace wrist_ammo {
using Microsoft::WRL::ComPtr;
struct Panel { V3 center{},right{},up{}; float width=0; };
static constexpr float FirearmAspect=float(xr::WAmmoH)/xr::WAmmoW;
struct Params {
    float center[4],right[4],up[4],distance[4],depthMapping[4];
};
static const char shader[]=R"(
cbuffer PanelData : register(b0) {
    float4 center, right, up, distanceToEye, depthMapping;
}
Texture2D<float> scene : register(t0);
Texture2D<float4> digits : register(t1);
SamplerState linearClamp : register(s0);
struct Pixel { float4 position:SV_Position; float2 uv:TEXCOORD0; float distance:TEXCOORD1; };
Pixel VS(uint vertex:SV_VertexID) {
    Pixel p;
    p.uv=float2(vertex&1,vertex>>1);
    float2 xy=p.uv*float2(2,-2)+float2(-1,1);
    p.position=center+xy.x*right+xy.y*up;
    p.distance=distanceToEye.x+dot(xy,distanceToEye.yz);
    return p;
}
float4 PS(Pixel p):SV_Target {
    float z=scene.Load(int3(p.position.xy*depthMapping.xy,0))*depthMapping.z;
    if(z>0) clip(z-p.distance+.001);
    return digits.Sample(linearClamp,p.uv);
})";

struct Graphics {
    ComPtr<ID3D10VertexShader> vs;
    ComPtr<ID3D10PixelShader> ps;
    ComPtr<ID3D10ShaderResourceView> scene;
    ComPtr<ID3D10RenderTargetView> target;
    ComPtr<ID3D10SamplerState> sampler;
    ComPtr<ID3D10RasterizerState> raster;
    ComPtr<ID3D10DepthStencilState> noDepth;
    ComPtr<ID3D10BlendState> blend;
    ComPtr<ID3D10StateBlock> saved;
    ComPtr<ID3D10Buffer> constants;
    ID3D10Texture2D *colorOwner=nullptr,*depthOwner=nullptr; // views keep these alive
    ID3D10Device* owner=nullptr;
    bool ready=false;
};
static Graphics gpu;
template<unsigned Width,unsigned Height> struct Artwork {
    uint32_t pixels[Width*Height]{};
    ComPtr<ID3D10Texture2D> texture;
    ComPtr<ID3D10ShaderResourceView> view;
    bool dirty=true;

    void Update(const uint32_t (&rgba)[Width*Height]) {
        memcpy(pixels,rgba,sizeof pixels);
        dirty=true;
    }
    void Reset() {view.Reset();texture.Reset();dirty=true;}
    ID3D10ShaderResourceView* Bind(ID3D10Device* dev) {
        if(!view) {
            D3D10_TEXTURE2D_DESC d{};
            d.Width=Width;d.Height=Height;d.ArraySize=d.MipLevels=d.SampleDesc.Count=1;
            d.Format=DXGI_FORMAT_R8G8B8A8_UNORM;d.BindFlags=D3D10_BIND_SHADER_RESOURCE;
            if(FAILED(dev->CreateTexture2D(&d,nullptr,texture.ReleaseAndGetAddressOf()))
                || FAILED(dev->CreateShaderResourceView(texture.Get(),nullptr,&view))) return nullptr;
        }
        if(dirty) {dev->UpdateSubresource(texture.Get(),0,nullptr,pixels,Width*4,0);dirty=false;}
        return view.Get();
    }
};
static Artwork<xr::WAmmoW,xr::WAmmoH> firearm;
static Artwork<64,256> slider,radioButtons;
static Artwork<48,48> radioToggle;
static constexpr int RadioTitleWidth=624,RadioTitleHeight=96;
static constexpr float RadioTitleAspect=float(RadioTitleHeight)/RadioTitleWidth;
static Artwork<RadioTitleWidth,RadioTitleHeight> radioTitle;
static Artwork<xr::GrenW,xr::GrenH> grenade;
static bool Init(ID3D10Device* dev) {
    auto& g=gpu;
    if(g.owner==dev) return g.ready;
    g={};
    g.owner=dev;
    static HMODULE compiler=LoadLibraryW(L"d3dcompiler_47.dll");
    using Compile=HRESULT(WINAPI*)(const void*,SIZE_T,const char*,const void*,void*,const char*,const char*,UINT,UINT,ID3D10Blob**,ID3D10Blob**);
    const auto compile=compiler?reinterpret_cast<Compile>(GetProcAddress(compiler,"D3DCompile")):nullptr;
    ComPtr<ID3D10Blob> v,p;
    if(!compile || FAILED(compile(shader,sizeof shader-1,"wrist ammo",nullptr,nullptr,"VS","vs_4_0",0,0,&v,nullptr))
        || FAILED(compile(shader,sizeof shader-1,"wrist ammo",nullptr,nullptr,"PS","ps_4_0",0,0,&p,nullptr))) return false;
    D3D10_BUFFER_DESC buffer{};
    buffer.ByteWidth=sizeof(Params);buffer.BindFlags=D3D10_BIND_CONSTANT_BUFFER;
    D3D10_RASTERIZER_DESC raster{};
    raster.FillMode=D3D10_FILL_SOLID;raster.CullMode=D3D10_CULL_NONE;raster.DepthClipEnable=TRUE;
    D3D10_DEPTH_STENCIL_DESC dd{};
    dd.DepthFunc=D3D10_COMPARISON_ALWAYS;
    D3D10_BLEND_DESC blend{};
    blend.BlendEnable[0]=TRUE;blend.SrcBlend=blend.SrcBlendAlpha=D3D10_BLEND_ONE;
    blend.DestBlend=blend.DestBlendAlpha=D3D10_BLEND_INV_SRC_ALPHA;
    blend.BlendOp=blend.BlendOpAlpha=D3D10_BLEND_OP_ADD;
    blend.RenderTargetWriteMask[0]=D3D10_COLOR_WRITE_ENABLE_RED|D3D10_COLOR_WRITE_ENABLE_GREEN|D3D10_COLOR_WRITE_ENABLE_BLUE;
    D3D10_SAMPLER_DESC sampler{};
    sampler.Filter=D3D10_FILTER_MIN_MAG_MIP_LINEAR;sampler.MaxLOD=D3D10_FLOAT32_MAX;sampler.ComparisonFunc=D3D10_COMPARISON_NEVER;
    sampler.AddressU=sampler.AddressV=sampler.AddressW=D3D10_TEXTURE_ADDRESS_CLAMP;
    static HMODULE runtime=LoadLibraryW(L"d3d10.dll");
    using Create=HRESULT(WINAPI*)(ID3D10Device*,D3D10_STATE_BLOCK_MASK*,ID3D10StateBlock**);
    const auto create=runtime?reinterpret_cast<Create>(GetProcAddress(runtime,"D3D10CreateStateBlock")):nullptr;
    D3D10_STATE_BLOCK_MASK mask{};
    mask.VS=mask.GS=mask.PS=mask.IAInputLayout=mask.IAPrimitiveTopology=mask.OMRenderTargets=1;
    mask.OMDepthStencilState=mask.OMBlendState=mask.RSViewports=mask.RSRasterizerState=1;
    mask.VSConstantBuffers[0]=mask.PSConstantBuffers[0]=mask.PSSamplers[0]=1;
    mask.PSShaderResources[0]=3;
    firearm.Reset();grenade.Reset();slider.Reset();radioButtons.Reset();radioToggle.Reset();radioTitle.Reset();
    g.ready=create && SUCCEEDED(create(dev,&mask,&g.saved))
        && SUCCEEDED(dev->CreateVertexShader(v->GetBufferPointer(),v->GetBufferSize(),&g.vs))
        && SUCCEEDED(dev->CreatePixelShader(p->GetBufferPointer(),p->GetBufferSize(),&g.ps))
        && SUCCEEDED(dev->CreateBuffer(&buffer,nullptr,&g.constants))
        && SUCCEEDED(dev->CreateSamplerState(&sampler,&g.sampler))
        && SUCCEEDED(dev->CreateRasterizerState(&raster,&g.raster))
        && SUCCEEDED(dev->CreateDepthStencilState(&dd,&g.noDepth))
        && SUCCEEDED(dev->CreateBlendState(&blend,&g.blend));
    LOG("wrist ammo: depth-tested panel %s",g.ready?"ready":"unavailable");
    return g.ready;
}
static bool PrepareEye() {
    if(!g_eyeTex || !g_eyeLinTex || !Init(g_dev10)) return false;
    auto& g=gpu;
    if(g.colorOwner!=g_eyeTex) {
        if(FAILED(g_dev10->CreateRenderTargetView(g_eyeTex,nullptr,g.target.ReleaseAndGetAddressOf()))) {g.colorOwner=nullptr;return false;}
        g.colorOwner=g_eyeTex;
    }
    if(g.depthOwner!=g_eyeLinTex) {
        if(FAILED(g_dev10->CreateShaderResourceView(g_eyeLinTex,nullptr,g.scene.ReleaseAndGetAddressOf()))) {g.depthOwner=nullptr;return false;}
        g.depthOwner=g_eyeLinTex;
    }
    return true;
}
static void Draw(const Panel& weapon,const Panel& throwable,const Panel& volume,const Panel& buttons,const Panel& toggle,const Panel& title,const float* vp,V3 eye,V3 forward,float farPlane) {
    if(!PrepareEye())return;
    auto& g=gpu;
    D3D10_TEXTURE2D_DESC color,depth;
    g_eyeTex->GetDesc(&color);g_eyeLinTex->GetDesc(&depth);
    if(FAILED(g.saved->Capture()))return;
    D3D10_VIEWPORT viewport{0,0,color.Width,color.Height,0,1};
    float factors[4]{};
    g_dev10->OMSetRenderTargets(1,g.target.GetAddressOf(),nullptr);
    g_dev10->OMSetBlendState(g.blend.Get(),factors,UINT_MAX);g_dev10->OMSetDepthStencilState(g.noDepth.Get(),0);
    g_dev10->RSSetViewports(1,&viewport);g_dev10->RSSetState(g.raster.Get());
    g_dev10->IASetInputLayout(nullptr);g_dev10->IASetPrimitiveTopology(D3D10_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    g_dev10->GSSetShader(nullptr);g_dev10->VSSetShader(g.vs.Get());g_dev10->PSSetShader(g.ps.Get());
    g_dev10->PSSetShaderResources(0,1,g.scene.GetAddressOf());g_dev10->PSSetSamplers(0,1,g.sampler.GetAddressOf());
    g_dev10->VSSetConstantBuffers(0,1,g.constants.GetAddressOf());g_dev10->PSSetConstantBuffers(0,1,g.constants.GetAddressOf());
    auto drawPanel=[&](const Panel& panel,float aspect,ID3D10ShaderResourceView* ink) {
        if(!ink) return;
        const V3 right=panel.right*(panel.width*.5f),up=panel.up*(panel.width*.5f*aspect);
        Params data{};
        for(unsigned i=0;i<4;++i) {
            const V3 column{vp[i],vp[i+4],vp[i+8]};
            data.center[i]=Dot(panel.center,column)+vp[i+12];
            data.right[i]=Dot(right,column);data.up[i]=Dot(up,column);
        }
        data.distance[0]=Dot(panel.center-eye,forward);
        data.distance[1]=Dot(right,forward);data.distance[2]=Dot(up,forward);
        data.depthMapping[0]=float(depth.Width)/color.Width;data.depthMapping[1]=float(depth.Height)/color.Height;
        data.depthMapping[2]=dlssfc2::LinearDepthScale(farPlane);
        g_dev10->UpdateSubresource(g.constants.Get(),0,nullptr,&data,0,0);
        g_dev10->PSSetShaderResources(1,1,&ink);
        g_dev10->Draw(4,0);
    };
    if(weapon.width>0) drawPanel(weapon,FirearmAspect,firearm.Bind(g_dev10));
    if(throwable.width>0) drawPanel(throwable,float(xr::GrenH)/xr::GrenW,grenade.Bind(g_dev10));
    if(volume.width>0)drawPanel(volume,4,slider.Bind(g_dev10));
    if(buttons.width>0)drawPanel(buttons,4,radioButtons.Bind(g_dev10));
    if(toggle.width>0)drawPanel(toggle,1,radioToggle.Bind(g_dev10));
    if(title.width>0)drawPanel(title,RadioTitleAspect,radioTitle.Bind(g_dev10));
    g.saved->Apply();g.saved->ReleaseAllDeviceObjects();
}
}
