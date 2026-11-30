// Small stereo presentation pass. Read native scene depth and restore every
// D3D10 state; never move an inventory entity or synthesize a gameplay object.
#include "common/throwable_mesh.h"
namespace throwable_draw {
static const char shader[]=R"(
Texture2D<float> depth : register(t0);
cbuffer Params : register(b0) {float2 imageSize;float2 depthSize;float depthScale;float3 pad;};
struct V {float4 p:POSITION;float4 c:COLOR;};
struct P {float4 p:SV_Position;float4 c:COLOR;};
P vs(V i){P o;o.p=i.p;o.c=i.c;return o;}
float4 ps(P i):SV_Target {
 float scene=depth.Load(int3(i.p.xy*depthSize/imageSize,0))*depthScale;
 if(scene>0)clip(scene-i.c.w+.005);return float4(i.c.rgb,1);
})";
struct Vertex {float p[4],c[4];};
static ID3D10VertexShader* vs=nullptr;static ID3D10PixelShader* ps=nullptr;
static ID3D10InputLayout* layout=nullptr;static ID3D10Buffer *vertices=nullptr,*constants=nullptr;
static ID3D10RasterizerState* raster=nullptr;static ID3D10DepthStencilState* depthState=nullptr;
static ID3D10BlendState* blend=nullptr;static ID3D10StateBlock* state=nullptr;
static ID3D10Texture2D *color=nullptr,*depth=nullptr;
static ID3D10RenderTargetView* target=nullptr;static ID3D10ShaderResourceView* scene=nullptr;
static bool tried=false,ready=false;
static bool Init() {
    if(tried)return ready;tried=true;
    HMODULE compiler=LoadLibraryW(L"d3dcompiler_47.dll");
    using Compile=HRESULT(WINAPI*)(const void*,SIZE_T,const char*,const void*,void*,const char*,const char*,UINT,UINT,ID3D10Blob**,ID3D10Blob**);
    auto compile=compiler?(Compile)GetProcAddress(compiler,"D3DCompile"):nullptr;
    ID3D10Blob *v=nullptr,*p=nullptr,*error=nullptr;
    if(!compile || FAILED(compile(shader,sizeof shader-1,"throwable",nullptr,nullptr,"vs","vs_4_0",0,0,&v,&error))
        || FAILED(compile(shader,sizeof shader-1,"throwable",nullptr,nullptr,"ps","ps_4_0",0,0,&p,&error))) {
        LOG("throw-149: mesh shader failed: %s",error?(const char*)error->GetBufferPointer():"compiler unavailable");
        if(v)v->Release();if(p)p->Release();if(error)error->Release();return false;
    }
    D3D10_INPUT_ELEMENT_DESC elements[]={{"POSITION",0,DXGI_FORMAT_R32G32B32A32_FLOAT,0,0,D3D10_INPUT_PER_VERTEX_DATA,0},{"COLOR",0,DXGI_FORMAT_R32G32B32A32_FLOAT,0,16,D3D10_INPUT_PER_VERTEX_DATA,0}};
    bool ok=SUCCEEDED(g_dev10->CreateVertexShader(v->GetBufferPointer(),v->GetBufferSize(),&vs))
        && SUCCEEDED(g_dev10->CreatePixelShader(p->GetBufferPointer(),p->GetBufferSize(),&ps))
        && SUCCEEDED(g_dev10->CreateInputLayout(elements,2,v->GetBufferPointer(),v->GetBufferSize(),&layout));
    v->Release();p->Release();if(error)error->Release();
    D3D10_BUFFER_DESC bd{};bd.ByteWidth=2048*sizeof(Vertex);bd.Usage=D3D10_USAGE_DYNAMIC;bd.BindFlags=D3D10_BIND_VERTEX_BUFFER;bd.CPUAccessFlags=D3D10_CPU_ACCESS_WRITE;
    ok=ok&&SUCCEEDED(g_dev10->CreateBuffer(&bd,nullptr,&vertices));
    bd.ByteWidth=32;bd.BindFlags=D3D10_BIND_CONSTANT_BUFFER;ok=ok&&SUCCEEDED(g_dev10->CreateBuffer(&bd,nullptr,&constants));
    D3D10_RASTERIZER_DESC rd{};rd.FillMode=D3D10_FILL_SOLID;rd.CullMode=D3D10_CULL_BACK;rd.FrontCounterClockwise=FALSE;rd.DepthClipEnable=TRUE;
    ok=ok&&SUCCEEDED(g_dev10->CreateRasterizerState(&rd,&raster));
    D3D10_DEPTH_STENCIL_DESC dd{};ok=ok&&SUCCEEDED(g_dev10->CreateDepthStencilState(&dd,&depthState));
    D3D10_BLEND_DESC bl{};bl.RenderTargetWriteMask[0]=D3D10_COLOR_WRITE_ENABLE_ALL;ok=ok&&SUCCEEDED(g_dev10->CreateBlendState(&bl,&blend));
    HMODULE d10=GetModuleHandleW(L"d3d10.dll");if(!d10)d10=LoadLibraryW(L"d3d10.dll");
    using Create=HRESULT(WINAPI*)(ID3D10Device*,D3D10_STATE_BLOCK_MASK*,ID3D10StateBlock**);
    using Mask=HRESULT(WINAPI*)(D3D10_STATE_BLOCK_MASK*);
    auto create=d10?(Create)GetProcAddress(d10,"D3D10CreateStateBlock"):nullptr;
    auto all=d10?(Mask)GetProcAddress(d10,"D3D10StateBlockMaskEnableAll"):nullptr;
    D3D10_STATE_BLOCK_MASK mask{};
    ok=ok&&create&&all&&SUCCEEDED(all(&mask))&&SUCCEEDED(create(g_dev10,&mask,&state));
    ready=ok;LOG("throw-149: depth-tested throwable presentation %s",ok?"ready":"failed");return ok;
}
static void Draw(const fc2vr::tracking::PoseFrame& frame,const XrView& view,const float tangent[4],float farPlane) {
    float raw[7];int kind=0;bool held=false;
    if(!g_eyeTex || !g_eyeLinTex || !controls::PhysicalThrowVisual(raw,kind,held) || !Init())return;
    if(color!=g_eyeTex) {
        if(target)target->Release();target=nullptr;if(color)color->Release();color=nullptr;
        if(FAILED(g_dev10->CreateRenderTargetView(g_eyeTex,nullptr,&target)))return;color=g_eyeTex;color->AddRef();
    }
    if(depth!=g_eyeLinTex) {
        if(scene)scene->Release();scene=nullptr;if(depth)depth->Release();depth=nullptr;
        if(FAILED(g_dev10->CreateShaderResourceView(g_eyeLinTex,nullptr,&scene)))return;depth=g_eyeLinTex;depth->AddRef();
    }
    static const auto grenade=fc2vr::throwing::Mesh(1,false),bottle=fc2vr::throwing::Mesh(2,false);
    static const auto pouchGrenade=fc2vr::throwing::Mesh(1,true),pouchBottle=fc2vr::throwing::Mesh(2,true);
    const auto& mesh=held?(kind==2?bottle:grenade):(kind==2?pouchBottle:pouchGrenade);
    Vertex data[2048];if(mesh.size()>2048)return;
    XrQuaternionf q{raw[3],raw[4],raw[5],raw[6]},inverse{-view.pose.orientation.x,-view.pose.orientation.y,-view.pose.orientation.z,view.pose.orientation.w};
    // Project LOCAL positions with this eye's actual (including jitter) FOV.
    // Forward eye distance is converted to native units for the depth compare.
    const float left=tangent[0],right=tangent[1],down=tangent[2],up=tangent[3];
    for(size_t i=0;i<mesh.size();++i) {
        const auto& m=mesh[i];const auto r=QRot(q,{m.x,m.y,m.z});
        const auto p=QRot(inverse,{r.x+raw[0]-view.pose.position.x,r.y+raw[1]-view.pose.position.y,r.z+raw[2]-view.pose.position.z});
        const float z=-p.z;
        data[i]={{(2*p.x-z*(right+left))/(right-left),(2*p.y-z*(up+down))/(up-down),z-.005f,z},{m.r,m.g,m.b,z*frame.worldScale}};
    }
    D3D10_TEXTURE2D_DESC cd{},dd{};color->GetDesc(&cd);depth->GetDesc(&dd);
    const float values[8]={float(cd.Width),float(cd.Height),float(dd.Width),float(dd.Height),dlssfc2::LinearDepthScale(farPlane),0,0,0};
    void* mapped=nullptr;if(FAILED(vertices->Map(D3D10_MAP_WRITE_DISCARD,0,&mapped)))return;
    memcpy(mapped,data,mesh.size()*sizeof(Vertex));vertices->Unmap();
    if(FAILED(constants->Map(D3D10_MAP_WRITE_DISCARD,0,&mapped)))return;memcpy(mapped,values,sizeof values);constants->Unmap();
    if(FAILED(state->Capture()))return;
    const UINT stride=sizeof(Vertex),offset=0;float factor[4]{};
    D3D10_VIEWPORT viewport{0,0,cd.Width,cd.Height,0,1};
    g_dev10->OMSetRenderTargets(1,&target,nullptr);g_dev10->RSSetViewports(1,&viewport);g_dev10->RSSetState(raster);
    g_dev10->OMSetDepthStencilState(depthState,0);g_dev10->OMSetBlendState(blend,factor,0xffffffff);
    g_dev10->IASetInputLayout(layout);g_dev10->IASetVertexBuffers(0,1,&vertices,&stride,&offset);g_dev10->IASetPrimitiveTopology(D3D10_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_dev10->VSSetShader(vs);g_dev10->GSSetShader(nullptr);g_dev10->PSSetShader(ps);g_dev10->PSSetShaderResources(0,1,&scene);g_dev10->PSSetConstantBuffers(0,1,&constants);
    g_dev10->Draw(UINT(mesh.size()),0);state->Apply();state->ReleaseAllDeviceObjects();
}
}
