#include "physical_scope_draw.h"
#include <d3d10effect.h>
#include <d3dcompiler.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace physical_scope_draw {
namespace {
const char Shader[]=R"(
Texture2D<float4> scene : register(t0);
Texture2D<float> depth : register(t1);
Texture2D<float4> reticle : register(t2);
SamplerState linearClamp : register(s0);
cbuffer Params : register(b0) {
 row_major float4x4 vp;
 float4 eye,forward,center,right,up;
 float4 imageMap,reticleMap,dimensions,geometry,options;
 float4 edges[32];
};
struct Vertex {float2 local:POSITION;float2 uv:TEXCOORD;float4 color:COLOR;};
struct Pixel {float4 position:SV_Position;float2 local:TEXCOORD0;float2 uv:TEXCOORD1;float4 color:COLOR;float distance:TEXCOORD2;};
Pixel VS(Vertex v) {
 Pixel p;
 p.local=options.z>.5 ? v.local*reticleMap.xy+imageMap.zw : v.local;
 float3 w=center.xyz+right.xyz*(p.local.x*geometry.x)+up.xyz*(p.local.y*geometry.y);
 p.position=mul(float4(w,1),vp);
 // The native weapon is a near pass. Keep this tiny physical lens visible
 // inside the normal eye near plane; scene-depth comparison still applies.
 p.position.z=max(p.position.z,p.position.w*.00001);
 p.distance=dot(w-eye.xyz,forward.xyz);
 p.uv=v.uv;p.color=v.color;
 return p;
}
float4 PS(Pixel p):SV_Target {
 clip(p.distance-.00001);
 [loop]for(int i=0;i<(int)options.w;++i)clip(dot(float3(p.local,1),edges[i].xyz));
 int2 pixel=clamp(int2(p.position.xy*dimensions.zw/dimensions.xy),int2(0,0),int2(dimensions.zw)-1);
 float measured=depth.Load(int3(pixel,0))*geometry.z;
 if(!isfinite(measured))discard;
 // Dunia uses zero for cleared/far pixels, as in its existing prop renderer.
 if(measured>0)clip(measured-p.distance+geometry.w);
 if(options.z>.5) {
   float4 tex=reticle.Sample(linearClamp,p.uv);
   if(options.y>.5)clip(tex.a-.5);
   float4 result=tex*p.color;
   // Stock black-bar material alpha-tests but does not alpha-blend.
   // Accepted texels are opaque; only the presentation eye-box fades them.
   if(options.y>.5)result.a=p.color.a;
   result.a*=options.x;
   clip(result.a-.001);
   return result;
 }
 float2 uv=.5+(p.local-imageMap.zw)*imageMap.xy*float2(.5,-.5);
 float3 color=0;
 if(all(uv>=0)&&all(uv<=1))color=scene.Sample(linearClamp,uv).rgb;
 return float4(color*options.x,1);
}
)";
struct Params {
    float vp[16],eye[4],forward[4],center[4],right[4],up[4];
    float imageMap[4],reticleMap[4],dimensions[4],geometry[4],options[4];
    float edges[32][4];
};
static_assert(sizeof(Params)%16==0 && sizeof(ReticleVertex)==32);
template<class T> void Drop(T*& p){if(p){p->Release();p=nullptr;}}
struct Mesh {
    ID3D10Buffer* vertices=nullptr;unsigned count=0;bool alphaTest=false;
    void Release(){Drop(vertices);count=0;}
};
struct ReticleGpu {
    uint64_t key=0;Mesh runs[4]{};unsigned count=0;ID3D10ShaderResourceView* image=nullptr;
    void Release(){for(auto& run:runs)run.Release();Drop(image);key=0;count=0;}
};
struct State {
    ID3D10Device* device=nullptr;
    ID3D10VertexShader* vs=nullptr;ID3D10PixelShader* ps=nullptr;
    ID3D10InputLayout* layout=nullptr;ID3D10Buffer *constants=nullptr,*polygon=nullptr;
    ID3D10SamplerState* sampler=nullptr;ID3D10RasterizerState* raster=nullptr;
    ID3D10DepthStencilState* depthState=nullptr;ID3D10BlendState* blend=nullptr;
    ID3D10StateBlock* state=nullptr;
    ID3D10Texture2D *scene=nullptr,*targetTexture=nullptr,*depthTexture=nullptr;
    ID3D10ShaderResourceView *sceneView=nullptr,*depthView=nullptr;
    ID3D10RenderTargetView* target=nullptr;
    D3D10_TEXTURE2D_DESC sceneDesc{},targetDesc{},depthDesc{};
    Token token{};bool valid=false;
    ReticleGpu reticles[8]{};
    HMODULE compiler=nullptr,runtime=nullptr;
} s;
bool Finite(const float* p,size_t n){for(size_t i=0;i<n;++i)if(!std::isfinite(p[i]))return false;return true;}
float Dot(const float* a,const float* b){return a[0]*b[0]+a[1]*b[1]+a[2]*b[2];}
float Smooth(float a,float b,float x){const float t=std::clamp((x-a)/(b-a),0.f,1.f);return t*t*(3-2*t);}
bool Same(Token a,Token b){return a.frame==b.frame && a.weapon==b.weapon && a.profile==b.profile;}
bool DeviceTexture(ID3D10Device* device,ID3D10Texture2D* texture,D3D10_TEXTURE2D_DESC& desc) {
    if(!device || !texture)return false;ID3D10Device* owner=nullptr;texture->GetDevice(&owner);
    const bool same=owner==device;Drop(owner);if(!same)return false;texture->GetDesc(&desc);
    return desc.Width && desc.Height && desc.Width<=16384 && desc.Height<=16384 && desc.ArraySize==1 && desc.MipLevels;
}
DXGI_FORMAT ColorFormat(DXGI_FORMAT format) {
    switch(format) {
    case DXGI_FORMAT_R8G8B8A8_TYPELESS:return DXGI_FORMAT_R8G8B8A8_UNORM;
    case DXGI_FORMAT_B8G8R8A8_TYPELESS:return DXGI_FORMAT_B8G8R8A8_UNORM;
    case DXGI_FORMAT_R16G16B16A16_TYPELESS:return DXGI_FORMAT_R16G16B16A16_FLOAT;
    case DXGI_FORMAT_R10G10B10A2_TYPELESS:return DXGI_FORMAT_R10G10B10A2_UNORM;
    case DXGI_FORMAT_R8G8B8A8_UNORM:case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
    case DXGI_FORMAT_B8G8R8A8_UNORM:case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
    case DXGI_FORMAT_R16G16B16A16_FLOAT:case DXGI_FORMAT_R11G11B10_FLOAT:
    case DXGI_FORMAT_R10G10B10A2_UNORM:return format;
    default:return DXGI_FORMAT_UNKNOWN;
    }
}
DXGI_FORMAT DepthFormat(DXGI_FORMAT format) {
    if(format==DXGI_FORMAT_R32_TYPELESS)return DXGI_FORMAT_R32_FLOAT;
    if(format==DXGI_FORMAT_R16_TYPELESS)return DXGI_FORMAT_R16_FLOAT;
    switch(format) {
    case DXGI_FORMAT_R32_FLOAT:case DXGI_FORMAT_R16_FLOAT:case DXGI_FORMAT_R16_UNORM:
    case DXGI_FORMAT_R32G32_FLOAT:case DXGI_FORMAT_R16G16_FLOAT:case DXGI_FORMAT_R32G32B32A32_FLOAT:return format;
    default:return DXGI_FORMAT_UNKNOWN;
    }
}
struct Restore {
    bool captured=false;
    Restore(){captured=s.state && SUCCEEDED(s.state->Capture());}
    ~Restore(){if(captured){s.state->Apply();s.state->ReleaseAllDeviceObjects();}}
};
bool Upload(const Params& params) {
    void* data=nullptr;if(FAILED(s.constants->Map(D3D10_MAP_WRITE_DISCARD,0,&data)))return false;
    std::memcpy(data,&params,sizeof params);s.constants->Unmap();return true;
}
ReticleGpu* Reticle(const ReticleView& view) {
    if(!view.key || !view.runCount || view.runCount>4)return nullptr;
    for(auto& asset:s.reticles)if(asset.key==view.key)return &asset;
    ReticleGpu* destination=nullptr;for(auto& asset:s.reticles)if(!asset.key){destination=&asset;break;}
    if(!destination)return nullptr;
    ReticleGpu candidate{};
    bool valid=true;
    for(unsigned run=0;run<view.runCount && valid;++run) {
        const auto& input=view.runs[run];
        if(!input.vertices || !input.count || input.count%3 || input.count>16384){valid=false;break;}
        for(unsigned i=0;i<input.count;++i) {
            ReticleVertex v{};std::memcpy(&v,reinterpret_cast<const uint8_t*>(input.vertices)+i*sizeof v,sizeof v);
            if(!Finite(v.position,2)||!Finite(v.uv,2)||!Finite(v.color,4)
                || std::fabs(v.position[0])>32 || std::fabs(v.position[1])>32){valid=false;break;}
        }
        if(!valid)break;
        D3D10_BUFFER_DESC desc{};desc.ByteWidth=input.count*sizeof(ReticleVertex);desc.Usage=D3D10_USAGE_IMMUTABLE;desc.BindFlags=D3D10_BIND_VERTEX_BUFFER;
        D3D10_SUBRESOURCE_DATA data{input.vertices,0,0};
        valid=SUCCEEDED(s.device->CreateBuffer(&desc,&data,&candidate.runs[run].vertices));
        candidate.runs[run].count=input.count;candidate.runs[run].alphaTest=input.alphaTest;
    }
    const uint32_t white=0xffffffffu;
    const bool supplied=view.rgba!=nullptr;
    valid=valid && (!supplied || (view.width && view.height && view.width<=4096 && view.height<=4096));
    if(valid) {
        D3D10_TEXTURE2D_DESC desc{};desc.Width=supplied?view.width:1;desc.Height=supplied?view.height:1;
        desc.ArraySize=desc.MipLevels=desc.SampleDesc.Count=1;desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.Usage=D3D10_USAGE_IMMUTABLE;desc.BindFlags=D3D10_BIND_SHADER_RESOURCE;
        D3D10_SUBRESOURCE_DATA data{supplied?static_cast<const void*>(view.rgba):&white,desc.Width*4,0};
        ID3D10Texture2D* image=nullptr;valid=SUCCEEDED(s.device->CreateTexture2D(&desc,&data,&image));
        if(valid)valid=SUCCEEDED(s.device->CreateShaderResourceView(image,nullptr,&candidate.image));Drop(image);
    }
    if(!valid){candidate.Release();return nullptr;}
    candidate.key=view.key;candidate.count=view.runCount;*destination=candidate;return destination;
}
bool Views(ID3D10Texture2D* target,ID3D10Texture2D* depth) {
    D3D10_TEXTURE2D_DESC colorDesc{},depthDesc{};
    if(!DeviceTexture(s.device,target,colorDesc)||!DeviceTexture(s.device,depth,depthDesc)
        || !(colorDesc.BindFlags&D3D10_BIND_RENDER_TARGET) || !(depthDesc.BindFlags&D3D10_BIND_SHADER_RESOURCE)
        || depthDesc.SampleDesc.Count!=1 || ColorFormat(colorDesc.Format)==DXGI_FORMAT_UNKNOWN
        || DepthFormat(depthDesc.Format)==DXGI_FORMAT_UNKNOWN || target==depth)return false;
    if(s.targetTexture!=target) {
        D3D10_RENDER_TARGET_VIEW_DESC desc{};desc.Format=ColorFormat(colorDesc.Format);
        desc.ViewDimension=colorDesc.SampleDesc.Count>1?D3D10_RTV_DIMENSION_TEXTURE2DMS:D3D10_RTV_DIMENSION_TEXTURE2D;
        ID3D10RenderTargetView* view=nullptr;if(FAILED(s.device->CreateRenderTargetView(target,&desc,&view)))return false;
        Drop(s.target);Drop(s.targetTexture);s.target=view;s.targetTexture=target;target->AddRef();s.targetDesc=colorDesc;
    }
    if(s.depthTexture!=depth) {
        D3D10_SHADER_RESOURCE_VIEW_DESC desc{};desc.Format=DepthFormat(depthDesc.Format);
        desc.ViewDimension=D3D10_SRV_DIMENSION_TEXTURE2D;desc.Texture2D.MipLevels=1;
        ID3D10ShaderResourceView* view=nullptr;if(FAILED(s.device->CreateShaderResourceView(depth,&desc,&view)))return false;
        Drop(s.depthView);Drop(s.depthTexture);s.depthView=view;s.depthTexture=depth;depth->AddRef();s.depthDesc=depthDesc;
    }
    return true;
}
bool Prepare(const DrawParams& input,Params& out,ReticleVertex (&vertices)[96],unsigned& count) {
    if(input.apertureCount<3 || input.apertureCount>32 || !Finite(input.viewProjection,16)
        || !Finite(input.eye,3)||!Finite(input.forward,3)||!Finite(input.center,3)
        || !Finite(input.right,3)||!Finite(input.up,3)||!Finite(input.axis,3)
        || !Finite(input.halfSize,2)||!Finite(input.sourceTan,2)||!Finite(input.imageTan,2)||!Finite(input.reticleTan,2)
        || !std::isfinite(input.linearDepthScale) || input.linearDepthScale<=0 || !std::isfinite(input.depthBias)
        || !std::isfinite(input.visibility) || input.visibility<=0 || input.visibility>1)return false;
    for(int i=0;i<2;++i)if(input.halfSize[i]<=0 || input.halfSize[i]>.5f || input.sourceTan[i]<=0
        || input.sourceTan[i]>10 || input.imageTan[i]<=0 || input.imageTan[i]>10 || input.reticleTan[i]<=0
        || input.reticleTan[i]>10)return false;
    for(const auto* axis:{input.right,input.up,input.axis,input.forward})if(std::fabs(Dot(axis,axis)-1)>.03f)return false;
    if(std::fabs(Dot(input.right,input.up))>.02f || std::fabs(Dot(input.right,input.axis))>.02f
        || std::fabs(Dot(input.up,input.axis))>.02f)return false;
    const float limits[]{input.minRelief,input.clearRelief,input.maxRelief,input.clearPupilRadius,input.exitPupilRadius};
    if(!Finite(limits,5) || input.minRelief<=0 || input.clearRelief<=input.minRelief || input.maxRelief<=input.clearRelief
        || input.clearPupilRadius<0 || input.exitPupilRadius<=input.clearPupilRadius)return false;
    float delta[3];for(int i=0;i<3;++i)delta[i]=input.eye[i]-input.center[i];
    const float distance=-Dot(delta,input.axis),x=Dot(delta,input.right),y=Dot(delta,input.up);
    if(distance<=.0001f)return false;
    const float radial=std::hypot(x,y);
    const float eyeBox=Smooth(input.minRelief*.5f,input.minRelief,distance)
        *(1-Smooth(input.clearRelief,input.maxRelief,distance))
        *(1-Smooth(input.clearPupilRadius,input.exitPupilRadius,radial))*input.visibility;
    out={};std::memcpy(out.vp,input.viewProjection,sizeof out.vp);
    std::memcpy(out.eye,input.eye,12);std::memcpy(out.forward,input.forward,12);std::memcpy(out.center,input.center,12);
    std::memcpy(out.right,input.right,12);std::memcpy(out.up,input.up,12);
    for(int i=0;i<2;++i){out.imageMap[i]=input.imageTan[i]/input.sourceTan[i];out.reticleMap[i]=input.reticleTan[i]/input.imageTan[i];}
    out.imageMap[2]=x/input.halfSize[0];out.imageMap[3]=y/input.halfSize[1];
    out.geometry[0]=input.halfSize[0];out.geometry[1]=input.halfSize[1];out.geometry[2]=input.linearDepthScale;
    out.geometry[3]=std::clamp(input.depthBias,0.f,.002f);out.options[0]=eyeBox;out.options[3]=float(input.apertureCount);
    float points[32][2]{},middle[2]{};float area=0;
    for(unsigned i=0;i<input.apertureCount;++i) {
        if(!Finite(input.aperture[i],2))return false;
        for(int k=0;k<2;++k){points[i][k]=input.aperture[i][k]/input.halfSize[k];if(std::fabs(points[i][k])>2)return false;middle[k]+=points[i][k]/input.apertureCount;}
    }
    for(unsigned i=0;i<input.apertureCount;++i){const unsigned next=(i+1)%input.apertureCount;area+=points[i][0]*points[next][1]-points[next][0]*points[i][1];}
    if(std::fabs(area)<.0001f)return false;const float sign=area>0?1.f:-1.f;
    count=0;
    for(unsigned i=0;i<input.apertureCount;++i) {
        const unsigned next=(i+1)%input.apertureCount;const float dx=points[next][0]-points[i][0],dy=points[next][1]-points[i][1];
        const float length=std::hypot(dx,dy);if(length<.00001f)return false;
        auto& edge=out.edges[i];edge[0]=-dy/length*sign;edge[1]=dx/length*sign;
        edge[2]=-(edge[0]*points[i][0]+edge[1]*points[i][1]);
        for(unsigned j=0;j<input.apertureCount;++j)if(edge[0]*points[j][0]+edge[1]*points[j][1]+edge[2]<-.0001f)return false;
        for(const auto* point:{middle,points[i],points[next]}) {
            auto& vertex=vertices[count++];vertex={};std::memcpy(vertex.position,point,8);
            for(float& channel:vertex.color)channel=1;
        }
    }
    return true;
}
}

void Release() {
    for(auto& asset:s.reticles)asset.Release();
    Drop(s.sceneView);Drop(s.scene);Drop(s.target);Drop(s.targetTexture);Drop(s.depthView);Drop(s.depthTexture);
    Drop(s.state);Drop(s.vs);Drop(s.ps);Drop(s.layout);Drop(s.constants);Drop(s.polygon);
    Drop(s.sampler);Drop(s.raster);Drop(s.depthState);Drop(s.blend);Drop(s.device);
    if(s.compiler)FreeLibrary(s.compiler);if(s.runtime)FreeLibrary(s.runtime);s={};
}
bool Init(ID3D10Device* device) {
    if(!device)return false;if(s.device==device && s.state)return true;Release();s.device=device;device->AddRef();
    s.compiler=LoadLibraryW(L"d3dcompiler_47.dll");if(!s.compiler)s.compiler=LoadLibraryW(L"d3dcompiler_43.dll");
    s.runtime=LoadLibraryW(L"d3d10.dll");
    using Compile=decltype(&D3DCompile);const auto compile=s.compiler?reinterpret_cast<Compile>(GetProcAddress(s.compiler,"D3DCompile")):nullptr;
    ID3DBlob *vs=nullptr,*ps=nullptr;
    bool valid=compile && SUCCEEDED(compile(Shader,sizeof Shader-1,"physical scope",nullptr,nullptr,"VS","vs_4_0",D3DCOMPILE_ENABLE_STRICTNESS,0,&vs,nullptr))
        && SUCCEEDED(compile(Shader,sizeof Shader-1,"physical scope",nullptr,nullptr,"PS","ps_4_0",D3DCOMPILE_ENABLE_STRICTNESS,0,&ps,nullptr));
    const D3D10_INPUT_ELEMENT_DESC elements[]{{"POSITION",0,DXGI_FORMAT_R32G32_FLOAT,0,0,D3D10_INPUT_PER_VERTEX_DATA,0},
        {"TEXCOORD",0,DXGI_FORMAT_R32G32_FLOAT,0,8,D3D10_INPUT_PER_VERTEX_DATA,0},
        {"COLOR",0,DXGI_FORMAT_R32G32B32A32_FLOAT,0,16,D3D10_INPUT_PER_VERTEX_DATA,0}};
    valid=valid && SUCCEEDED(device->CreateVertexShader(vs->GetBufferPointer(),vs->GetBufferSize(),&s.vs))
        && SUCCEEDED(device->CreatePixelShader(ps->GetBufferPointer(),ps->GetBufferSize(),&s.ps))
        && SUCCEEDED(device->CreateInputLayout(elements,3,vs->GetBufferPointer(),vs->GetBufferSize(),&s.layout));Drop(vs);Drop(ps);
    D3D10_BUFFER_DESC buffer{};buffer.ByteWidth=sizeof(Params);buffer.Usage=D3D10_USAGE_DYNAMIC;
    buffer.BindFlags=D3D10_BIND_CONSTANT_BUFFER;buffer.CPUAccessFlags=D3D10_CPU_ACCESS_WRITE;
    valid=valid && SUCCEEDED(device->CreateBuffer(&buffer,nullptr,&s.constants));
    buffer.ByteWidth=96*sizeof(ReticleVertex);buffer.BindFlags=D3D10_BIND_VERTEX_BUFFER;
    valid=valid && SUCCEEDED(device->CreateBuffer(&buffer,nullptr,&s.polygon));
    D3D10_SAMPLER_DESC sampler{};sampler.Filter=D3D10_FILTER_MIN_MAG_MIP_LINEAR;
    sampler.AddressU=sampler.AddressV=sampler.AddressW=D3D10_TEXTURE_ADDRESS_CLAMP;
    sampler.ComparisonFunc=D3D10_COMPARISON_NEVER;sampler.MaxLOD=D3D10_FLOAT32_MAX;
    valid=valid && SUCCEEDED(device->CreateSamplerState(&sampler,&s.sampler));
    D3D10_RASTERIZER_DESC raster{};raster.FillMode=D3D10_FILL_SOLID;raster.CullMode=D3D10_CULL_NONE;raster.DepthClipEnable=TRUE;
    valid=valid && SUCCEEDED(device->CreateRasterizerState(&raster,&s.raster));
    D3D10_DEPTH_STENCIL_DESC depth{};depth.DepthEnable=FALSE;depth.DepthWriteMask=D3D10_DEPTH_WRITE_MASK_ZERO;depth.DepthFunc=D3D10_COMPARISON_ALWAYS;
    valid=valid && SUCCEEDED(device->CreateDepthStencilState(&depth,&s.depthState));
    D3D10_BLEND_DESC blend{};blend.BlendEnable[0]=TRUE;blend.SrcBlend=D3D10_BLEND_SRC_ALPHA;blend.DestBlend=D3D10_BLEND_INV_SRC_ALPHA;
    blend.BlendOp=blend.BlendOpAlpha=D3D10_BLEND_OP_ADD;blend.SrcBlendAlpha=D3D10_BLEND_ONE;blend.DestBlendAlpha=D3D10_BLEND_INV_SRC_ALPHA;
    blend.RenderTargetWriteMask[0]=D3D10_COLOR_WRITE_ENABLE_ALL;
    valid=valid && SUCCEEDED(device->CreateBlendState(&blend,&s.blend));
    using Create=HRESULT(WINAPI*)(ID3D10Device*,D3D10_STATE_BLOCK_MASK*,ID3D10StateBlock**);
    using Enable=HRESULT(WINAPI*)(D3D10_STATE_BLOCK_MASK*);
    const auto create=s.runtime?reinterpret_cast<Create>(GetProcAddress(s.runtime,"D3D10CreateStateBlock")):nullptr;
    const auto enable=s.runtime?reinterpret_cast<Enable>(GetProcAddress(s.runtime,"D3D10StateBlockMaskEnableAll")):nullptr;
    D3D10_STATE_BLOCK_MASK mask{};valid=valid && create && enable && SUCCEEDED(enable(&mask)) && SUCCEEDED(create(device,&mask,&s.state));
    if(!valid)Release();return valid;
}
void InvalidateScene(){s.valid=false;}
bool StoreScene(ID3D10Device* device,ID3D10Texture2D* source,Token token) {
    s.valid=false;if(!token.weapon || !token.profile || !Init(device))return false;
    D3D10_TEXTURE2D_DESC original{};
    if(source==s.scene || !DeviceTexture(device,source,original) || ColorFormat(original.Format)==DXGI_FORMAT_UNKNOWN)return false;
    auto desc=original;desc.MipLevels=desc.ArraySize=1;desc.SampleDesc={1,0};desc.Format=ColorFormat(original.Format);
    desc.Usage=D3D10_USAGE_DEFAULT;desc.BindFlags=D3D10_BIND_SHADER_RESOURCE;desc.CPUAccessFlags=desc.MiscFlags=0;
    if(!s.scene || desc.Width!=s.sceneDesc.Width || desc.Height!=s.sceneDesc.Height || desc.Format!=s.sceneDesc.Format) {
        ID3D10Texture2D* texture=nullptr;ID3D10ShaderResourceView* view=nullptr;
        bool ok=SUCCEEDED(device->CreateTexture2D(&desc,nullptr,&texture));
        if(ok)ok=SUCCEEDED(device->CreateShaderResourceView(texture,nullptr,&view));
        if(!ok){Drop(texture);Drop(view);return false;}
        Drop(s.sceneView);Drop(s.scene);s.scene=texture;s.sceneView=view;s.sceneDesc=desc;
    }
    Restore restore;if(!restore.captured)return false;
    device->OMSetRenderTargets(0,nullptr,nullptr);
    ID3D10ShaderResourceView* empty[3]{};device->PSSetShaderResources(0,3,empty);
    if(original.SampleDesc.Count>1)device->ResolveSubresource(s.scene,0,source,0,desc.Format);
    else device->CopySubresourceRegion(s.scene,0,0,0,0,source,0,nullptr);
    if(FAILED(device->GetDeviceRemovedReason()))return false;
    s.token=token;s.valid=true;return true;
}
bool Draw(ID3D10Device* device,ID3D10Texture2D* target,ID3D10Texture2D* linearDepth,const DrawParams& input,DrawCall draw) {
    if(device!=s.device || !s.valid || !Same(s.token,input.token) || !s.state || target==s.scene)return false;
    Params params{};ReticleVertex vertices[96]{};unsigned count=0;
    if(!Prepare(input,params,vertices,count) || !Views(target,linearDepth))return false;
    auto* reticle=Reticle(input.reticle);if(!reticle)return false;
    params.dimensions[0]=float(s.targetDesc.Width);params.dimensions[1]=float(s.targetDesc.Height);
    params.dimensions[2]=float(s.depthDesc.Width);params.dimensions[3]=float(s.depthDesc.Height);
    void* mapped=nullptr;if(FAILED(s.polygon->Map(D3D10_MAP_WRITE_DISCARD,0,&mapped)))return false;
    std::memcpy(mapped,vertices,count*sizeof(ReticleVertex));s.polygon->Unmap();
    Restore restore;if(!restore.captured)return false;
    const UINT stride=sizeof(ReticleVertex),offset=0;const float factors[4]{};
    D3D10_VIEWPORT viewport{0,0,s.targetDesc.Width,s.targetDesc.Height,0,1};
    device->OMSetRenderTargets(1,&s.target,nullptr);device->OMSetBlendState(s.blend,factors,0xffffffff);
    device->OMSetDepthStencilState(s.depthState,0);device->RSSetState(s.raster);device->RSSetViewports(1,&viewport);
    device->SetPredication(nullptr,FALSE);device->SOSetTargets(0,nullptr,nullptr);
    device->IASetInputLayout(s.layout);device->IASetPrimitiveTopology(D3D10_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    device->VSSetShader(s.vs);device->GSSetShader(nullptr);device->PSSetShader(s.ps);
    device->VSSetConstantBuffers(0,1,&s.constants);device->PSSetConstantBuffers(0,1,&s.constants);
    ID3D10ShaderResourceView* textures[]{s.sceneView,s.depthView,reticle->image};
    device->PSSetShaderResources(0,3,textures);device->PSSetSamplers(0,1,&s.sampler);
    auto submit=[&](UINT n){if(draw)draw(device,n,0);else device->Draw(n,0);};
    if(!Upload(params))return false;device->IASetVertexBuffers(0,1,&s.polygon,&stride,&offset);submit(count);
    params.options[2]=1;
    for(unsigned i=0;i<reticle->count;++i) {
        const auto& run=reticle->runs[i];params.options[1]=run.alphaTest?1.f:0.f;
        if(!Upload(params))return false;
        device->IASetVertexBuffers(0,1,&run.vertices,&stride,&offset);submit(run.count);
    }
    ID3D10ShaderResourceView* empty[3]{};device->PSSetShaderResources(0,3,empty);
    return SUCCEEDED(device->GetDeviceRemovedReason());
}
}
