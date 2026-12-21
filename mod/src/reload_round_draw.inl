// Draw the locally extracted game meshes against each eye's scene depth.
// Dunia retains the projectile, ammo, and inventory objects.
namespace reload_round_draw {
static const char shader[]=R"(
Texture2D<float> depth : register(t0);
Texture2D<float4> albedo : register(t1);
Texture2D<float4> sceneColor : register(t2);
Texture2D<float4> repairLight : register(t3);
SamplerState sampleAlbedo : register(s0);
cbuffer Params : register(b0) {
    row_major float4x4 world;
    row_major float4x4 viewProjection;
    float4 eye, forward;
    float2 imageSize, depthSize;
    float depthScale;
    float3 surface;
    float4 lightDirection;
};
struct Vertex {float3 position:POSITION;float3 normal:NORMAL;float2 uv:TEXCOORD;};
struct Pixel {
    float4 position:SV_Position;
    float2 uv:TEXCOORD0;
    float distance:TEXCOORD1;
    float3 normal:TEXCOORD2;
    float3 view:TEXCOORD3;
};
Pixel VS(Vertex v) {
    Pixel p;
    float4 w=mul(float4(v.position,1),world);
    p.position=mul(w,viewProjection);
    p.distance=dot(w.xyz-eye.xyz,forward.xyz);
    p.normal=mul(float4(v.normal,0),world).xyz;
    p.view=eye.xyz-w.xyz;
    p.uv=v.uv;
    return p;
}
float4 ProbeVS(uint vertex:SV_VertexID):SV_Position {
    return float4(vertex==1 ? 3 : -1,vertex==2 ? -3 : 1,0,1);
}
float4 ProbePS():SV_Target {
    // Fit a small neighborhood around the actual bit and handle. The eye
    // image already contains the game's sky, local lights and post effects.
    float3 sum=0;
    float weight=0;
    [unroll] for(int anchor=0;anchor<3;++anchor) {
        float3 sampleWorld=world[3].xyz-world[0].xyz*(.0775*anchor)-world[2].xyz*(.145*anchor);
        float4 projected=mul(float4(sampleWorld,1),viewProjection);
        if(projected.w<=.05)continue;
        float distance=dot(sampleWorld-eye.xyz,forward.xyz);
        float2 uv=projected.xy/projected.w*float2(.5,-.5)+.5;
        float2 radius=.05/max(projected.w,.20)*float2(
            length(float3(viewProjection[0][0],viewProjection[1][0],viewProjection[2][0])),
            length(float3(viewProjection[0][1],viewProjection[1][1],viewProjection[2][1])));
        radius=clamp(radius,.012,.12);
        [unroll] for(int y=-1;y<=1;++y) {
            [unroll] for(int x=-1;x<=1;++x) {
                float2 tap=uv+radius*float2(x,y);
                if(any(tap<0)||any(tap>=1))continue;
                float measured=depth.Load(int3(tap*depthSize,0))*depthScale;
                float delta=measured-distance;
                if(measured<=0||delta<-.15||delta>1.40)continue;
                float w=(1-.23*anchor)*exp2(-3.0*abs(delta));
                sum+=sceneColor.Load(int3(tap*imageSize,0)).rgb*w;
                weight+=w;
            }
        }
    }
    return float4(sum/max(weight,.001),saturate(weight*.5));
}
float4 PS(Pixel p):SV_Target {
    float sceneDepth=depth.Load(int3(p.position.xy*depthSize/imageSize,0))*depthScale;
    if(sceneDepth>0)clip(sceneDepth-p.distance+.0015);
    // Retail arrow materials share two textures with different tiling and color.
    float2 tiling=surface.z==6 ? float2(9,3) : surface.z==7 ? float2(5,5) : float2(1,1);
    float4 material=albedo.Sample(sampleAlbedo,p.uv*tiling);
    if(surface.z<5)clip(material.a-.45);
    float3 n=normalize(p.normal);
    if(surface.z==1) {
        float light=.52+.38*saturate(dot(n,normalize(float3(-.33,.36,.87))));
        return float4(material.rgb*light,1);
    }
    float3 sun=normalize(lightDirection.xyz);
    float diffuse=saturate(dot(n,sun));
    float spec=pow(saturate(dot(n,normalize(sun+normalize(p.view)))),surface.y)*surface.x*diffuse;
    if(surface.z==8) {
        // Shaft RGB already contains the masked metal and wear. Alpha carries the local gloss.
        return float4(saturate(material.rgb*(.30+diffuse*float3(.67,.61,.52))+1.176471*spec*material.a),1);
    }
    if(surface.z>=5) {
        float3 tint=surface.z==5 ? float3(1.043137,1.027451,.980392) :
                    surface.z==6 ? float3(.784314,.713726,.713726) : float3(.156863,.094118,0);
        float3 glint=surface.z==5 ? .211765 : surface.z==6 ? 1.176471 : float3(.784314,.415686,.188235);
        return float4(saturate(material.rgb*tint*(.30+diffuse*float3(.67,.61,.52))+glint*spec),1);
    }
    if(surface.z>=2) {
        float4 nearby=repairLight.Load(int3(0,0,0));
        float luma=dot(nearby.rgb,float3(.2126,.7152,.0722));
        float ambient=lerp(.67,clamp(.22+1.85*luma,.28,1.18),nearby.a);
        float direct=lerp(.44,smoothstep(.10,.53,luma),nearby.a);
        float3 tint=lerp(1,clamp((nearby.rgb+.12)/(luma+.12),.73,1.27),nearby.a*.40);
        float3 lit=material.rgb*tint*ambient*(.73+.24*n.z+.32*diffuse*direct);
        float3 response=surface.z==2 ? float3(.90,.88,.75) : (surface.z==3 ? float3(.57,.61,.63) : float3(.71,.75,.78));
        float rim=pow(1-saturate(dot(n,normalize(p.view))),3);
        float reflectance=surface.z==3?.27:(surface.z==4?.12:.026);
        float3 reflected=nearby.rgb*nearby.a*reflectance*(.19+.81*rim);
        return float4(saturate(lit+response*spec*direct+reflected),1);
    }
    return float4(material.rgb*(.26+diffuse*float3(.67,.61,.52))+spec*float3(.92,.87,.77),1);
})";
struct Vertex {float position[3],normal[3],uv[2];};
struct Params {
    float world[16],viewProjection[16],eye[4],forward[4],imageSize[2],depthSize[2],depthScale,surface[3],sun[4];
};
struct Part {
    ID3D10Buffer* vertices=nullptr;
    ID3D10ShaderResourceView* albedo=nullptr;
    unsigned count=0;
    void Release() {if(vertices)vertices->Release();if(albedo)albedo->Release();*this={};}
};
static Part models[14][3];
static bool shaftFinishReady=false;
static ID3D10VertexShader* vs=nullptr;
static ID3D10PixelShader* ps=nullptr;
static ID3D10InputLayout* layout=nullptr;
static ID3D10Buffer* constants=nullptr;
static ID3D10SamplerState* sampler=nullptr;
static ID3D10RasterizerState* raster=nullptr;
static ID3D10DepthStencilState* depthState=nullptr;
static ID3D10BlendState* blend=nullptr;
static ID3D10StateBlock* state=nullptr;
static ID3D10Texture2D *color=nullptr,*depth=nullptr;
static ID3D10RenderTargetView* target=nullptr;
static ID3D10DepthStencilView* propDepth=nullptr;
static ID3D10ShaderResourceView* scene=nullptr;
static ID3D10VertexShader* probeVS=nullptr;
static ID3D10PixelShader* probePS=nullptr;
static ID3D10RenderTargetView* probeTarget=nullptr;
static ID3D10ShaderResourceView* probeResult=nullptr;
static ID3D10ShaderResourceView* probeSceneColor=nullptr;
static uint64_t probeFrame=UINT64_MAX;
static bool UploadPart(Part& part,const std::vector<Vertex>& data,const uint32_t* rgba,uint32_t width,uint32_t height) {
    const UINT count=static_cast<UINT>(data.size());
    D3D10_BUFFER_DESC vb{};
    vb.ByteWidth=count*sizeof(Vertex);vb.Usage=D3D10_USAGE_IMMUTABLE;vb.BindFlags=D3D10_BIND_VERTEX_BUFFER;
    const D3D10_SUBRESOURCE_DATA mesh{data.data(),0,0};
    if(FAILED(g_dev10->CreateBuffer(&vb,&mesh,&part.vertices)))return false;
    D3D10_TEXTURE2D_DESC td{};
    td.Width=width;td.Height=height;td.MipLevels=td.ArraySize=1;td.SampleDesc.Count=1;
    td.Format=DXGI_FORMAT_R8G8B8A8_UNORM;td.Usage=D3D10_USAGE_IMMUTABLE;td.BindFlags=D3D10_BIND_SHADER_RESOURCE;
    const D3D10_SUBRESOURCE_DATA image{rgba,width*4,0};
    ID3D10Texture2D* texture=nullptr;
    if(FAILED(g_dev10->CreateTexture2D(&td,&image,&texture)))return false;
    const auto hr=g_dev10->CreateShaderResourceView(texture,nullptr,&part.albedo);
    texture->Release();
    part.count=count;
    return SUCCEEDED(hr);
}
static bool LoadPart(FILE* file,Part& part,float maxExtent=.35f) {
    uint32_t header[3];
    if(fread(header,sizeof header,1,file)!=1)return false;
    const auto count=header[0],width=header[1],height=header[2];
    if(!count||count%3||count>8192||!width||!height||width>512||height>512)return false;
    std::vector<Vertex> data(count);
    std::vector<uint32_t> rgba(width*height);
    if(fread(data.data(),sizeof(Vertex),count,file)!=count || fread(rgba.data(),4,rgba.size(),file)!=rgba.size())return false;
    for(const auto& v:data) {
        for(float x:v.position)if(!std::isfinite(x) || std::fabs(x)>maxExtent)return false;
        for(float x:v.normal)if(!std::isfinite(x) || std::fabs(x)>1.01f)return false;
        for(float x:v.uv)if(!std::isfinite(x))return false;
    }
    return UploadPart(part,data,rgba.data(),width,height);
}

// Local Z runs from the socket to the engine. Build once alongside the ratchet.
static bool LoadExtension(Part& part) {
    std::vector<Vertex> mesh;
    const auto sleeve=[&](float radius,float bottom,float top,int sides) {
        for(int i=0;i<sides;++i) {
            const float a=6.2831853f*i/sides,b=6.2831853f*(i+1)/sides;
            const auto vertex=[&](float angle,float z) {
                mesh.push_back({{radius*std::cos(angle),radius*std::sin(angle),z},
                    {std::cos((a+b)*.5f),std::sin((a+b)*.5f),0},{}});
            };
            vertex(a,bottom);vertex(b,bottom);vertex(b,top);
            vertex(b,top);vertex(a,top);vertex(a,bottom);
        }
    };
    sleeve(.014f,-1.f,0.f,12);
    sleeve(.024f,-.066f,0.f,6);
    sleeve(.029f,-.98f,-.87f,6);
    const uint32_t chrome=0xffc1bcb8;
    return UploadPart(part,mesh,&chrome,1,1);
}
static bool LoadCrossbowShaft(Part& shaft) {
    char path[MAX_PATH];
    if(snprintf(path,sizeof path,"%sfc2vr_crossbow_shaft.bin",g_dir)>=int(sizeof path))return false;
    FILE* file=fopen(path,"rb");
    if(!file)return false;
    constexpr unsigned size=512;
    uint32_t header[3]{};
    std::vector<uint32_t> pixels(size*size);
    const bool valid=fread(header,sizeof header,1,file)==1 && header[0]==0x53423246 && header[1]==1 && header[2]==size
        && fread(pixels.data(),4,pixels.size(),file)==pixels.size() && fgetc(file)==EOF && !ferror(file);
    fclose(file);
    if(!valid)return false;

    D3D10_TEXTURE2D_DESC desc{};
    desc.Width=desc.Height=size;desc.ArraySize=desc.SampleDesc.Count=1;
    desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;desc.Usage=D3D10_USAGE_DEFAULT;
    desc.BindFlags=D3D10_BIND_SHADER_RESOURCE|D3D10_BIND_RENDER_TARGET;
    desc.MiscFlags=D3D10_RESOURCE_MISC_GENERATE_MIPS;
    ID3D10Texture2D* texture=nullptr;
    if(FAILED(g_dev10->CreateTexture2D(&desc,nullptr,&texture)))return false;
    ID3D10ShaderResourceView* finish=nullptr;
    const HRESULT hr=g_dev10->CreateShaderResourceView(texture,nullptr,&finish);
    if(SUCCEEDED(hr)) {
        g_dev10->UpdateSubresource(texture,0,nullptr,pixels.data(),size*4,0);
        g_dev10->GenerateMips(finish);
        if(shaft.albedo)shaft.albedo->Release();
        shaft.albedo=finish;
    }
    texture->Release();
    return SUCCEEDED(hr);
}
static bool LoadCrossbowModel() {
    char path[MAX_PATH];
    if(snprintf(path,sizeof path,"%sfc2vr_crossbow_bolt.bin",g_dir)>=int(sizeof path))return false;
    FILE* file=fopen(path,"rb");if(!file)return false;
    uint32_t header[3];
    bool valid=fread(header,sizeof header,1,file)==1 && header[0]==0x42433246 && header[1]==1 && header[2]==3;
    for(unsigned i=0;i<3 && valid;++i)valid=LoadPart(file,models[12][i],.55f);
    valid=valid && fgetc(file)==EOF && !ferror(file);fclose(file);
    shaftFinishReady=valid && LoadCrossbowShaft(models[12][1]);
    if(!valid)for(auto& part:models[12])part.Release();
    return valid;
}
static bool LoadModels() {
    char path[MAX_PATH];
    if(snprintf(path,sizeof path,"%sfc2vr_native_reload_rounds.bin",g_dir)>=int(sizeof path))return false;
    FILE* file=fopen(path,"rb");
    if(!file)return false;
    uint32_t header[3];
    bool valid=fread(header,sizeof header,1,file)==1 && header[0]==0x524d3246 && header[1]==2 && header[2]==5;
    for(const unsigned kind:{2u,5u,6u,7u,9u}) {
        uint32_t record[2];
        if(!valid || fread(record,sizeof record,1,file)!=1 || record[0]!=kind || record[1]!=2) {
            valid=false;break;
        }
        for(unsigned part=0;part<record[1];++part)if(!LoadPart(file,models[kind][part])){valid=false;break;}
    }
    valid=valid && fgetc(file)==EOF && !ferror(file);
    fclose(file);
    if(!valid)for(auto& model:models)for(auto& part:model)part.Release();
    return valid;
}
static bool LoadRepairModels() {
    char path[MAX_PATH];
    if (snprintf(path,sizeof path,"%sfc2vr_native_repair_tool.bin",g_dir)>=int(sizeof path)) return false;
    FILE* file=fopen(path,"rb");
    if (!file) return false;
    uint32_t header[2];
    const bool valid=fread(header,sizeof header,1,file)==1 && header[0]==0x54523246 && header[1]==2
        && LoadPart(file,models[10][0],.50f) && LoadPart(file,models[10][1],.50f)
        && LoadPart(file,models[10][2],.50f)
        && LoadPart(file,models[11][0]) && fgetc(file)==EOF && !ferror(file);
    fclose(file);
    if(valid && !LoadExtension(models[13][0])) models[13][0].Release();
    if (!valid) for (unsigned i:{10u,11u}) for (auto& part:models[i]) part.Release();
    return valid;
}
template<class Compile>
static bool InitRepairLighting(Compile compile) {
    if(!compile)return false;
    ID3D10Blob* v=nullptr;
    ID3D10Blob* p=nullptr;
    const bool shaders=SUCCEEDED(compile(shader,sizeof shader-1,"ratchet lighting",nullptr,nullptr,"ProbeVS","vs_4_0",0,0,&v,nullptr))
        && SUCCEEDED(compile(shader,sizeof shader-1,"ratchet lighting",nullptr,nullptr,"ProbePS","ps_4_0",0,0,&p,nullptr))
        && SUCCEEDED(g_dev10->CreateVertexShader(v->GetBufferPointer(),v->GetBufferSize(),&probeVS))
        && SUCCEEDED(g_dev10->CreatePixelShader(p->GetBufferPointer(),p->GetBufferSize(),&probePS));
    if(v)v->Release();
    if(p)p->Release();
    if(!shaders)return false;
    D3D10_TEXTURE2D_DESC desc{};
    desc.Width=desc.Height=desc.MipLevels=desc.ArraySize=desc.SampleDesc.Count=1;
    desc.Format=DXGI_FORMAT_R16G16B16A16_FLOAT;desc.BindFlags=D3D10_BIND_RENDER_TARGET|D3D10_BIND_SHADER_RESOURCE;
    ID3D10Texture2D* tex=nullptr;
    if(FAILED(g_dev10->CreateTexture2D(&desc,nullptr,&tex)))return false;
    const bool views=SUCCEEDED(g_dev10->CreateRenderTargetView(tex,nullptr,&probeTarget))
        && SUCCEEDED(g_dev10->CreateShaderResourceView(tex,nullptr,&probeResult));
    tex->Release();
    return views;
}
static bool Init() {
    static bool tried=false;
    if(tried)return state!=nullptr;
    tried=true;
    if(!LoadModels()) {LOG("reload-192: stock reload models unavailable");return false;}
    if (arms::VehicleRepairSupported()) LoadRepairModels();
    HMODULE compiler=LoadLibraryW(L"d3dcompiler_47.dll");
    using Compile=HRESULT(WINAPI*)(const void*,SIZE_T,const char*,const void*,void*,const char*,const char*,UINT,UINT,ID3D10Blob**,ID3D10Blob**);
    const auto compile=compiler?(Compile)GetProcAddress(compiler,"D3DCompile"):nullptr;
    ID3D10Blob *v=nullptr,*p=nullptr;
    bool ready=compile && SUCCEEDED(compile(shader,sizeof shader-1,"reload prop",nullptr,nullptr,"VS","vs_4_0",0,0,&v,nullptr))
        && SUCCEEDED(compile(shader,sizeof shader-1,"reload prop",nullptr,nullptr,"PS","ps_4_0",0,0,&p,nullptr));
    D3D10_INPUT_ELEMENT_DESC elements[]={{"POSITION",0,DXGI_FORMAT_R32G32B32_FLOAT,0,0,D3D10_INPUT_PER_VERTEX_DATA,0},
        {"NORMAL",0,DXGI_FORMAT_R32G32B32_FLOAT,0,12,D3D10_INPUT_PER_VERTEX_DATA,0},
        {"TEXCOORD",0,DXGI_FORMAT_R32G32_FLOAT,0,24,D3D10_INPUT_PER_VERTEX_DATA,0}};
    ready=ready && SUCCEEDED(g_dev10->CreateVertexShader(v->GetBufferPointer(),v->GetBufferSize(),&vs))
        && SUCCEEDED(g_dev10->CreatePixelShader(p->GetBufferPointer(),p->GetBufferSize(),&ps))
        && SUCCEEDED(g_dev10->CreateInputLayout(elements,3,v->GetBufferPointer(),v->GetBufferSize(),&layout));
    if(v)v->Release();
    if(p)p->Release();
    D3D10_BUFFER_DESC buffer{};
    buffer.ByteWidth=sizeof(Params);buffer.Usage=D3D10_USAGE_DYNAMIC;
    buffer.BindFlags=D3D10_BIND_CONSTANT_BUFFER;buffer.CPUAccessFlags=D3D10_CPU_ACCESS_WRITE;
    ready=ready && SUCCEEDED(g_dev10->CreateBuffer(&buffer,nullptr,&constants));
    D3D10_SAMPLER_DESC sd{};
    sd.Filter=D3D10_FILTER_MIN_MAG_MIP_LINEAR;sd.AddressU=sd.AddressV=sd.AddressW=D3D10_TEXTURE_ADDRESS_WRAP;
    sd.ComparisonFunc=D3D10_COMPARISON_NEVER;sd.MaxLOD=D3D10_FLOAT32_MAX;
    ready=ready && SUCCEEDED(g_dev10->CreateSamplerState(&sd,&sampler));
    D3D10_RASTERIZER_DESC rd{};
    rd.FillMode=D3D10_FILL_SOLID;rd.CullMode=D3D10_CULL_NONE;rd.DepthClipEnable=TRUE;
    ready=ready && SUCCEEDED(g_dev10->CreateRasterizerState(&rd,&raster));
    D3D10_DEPTH_STENCIL_DESC dd{};
    dd.DepthEnable=TRUE;dd.DepthWriteMask=D3D10_DEPTH_WRITE_MASK_ALL;dd.DepthFunc=D3D10_COMPARISON_LESS_EQUAL;
    ready=ready && SUCCEEDED(g_dev10->CreateDepthStencilState(&dd,&depthState));
    D3D10_BLEND_DESC bd{};bd.RenderTargetWriteMask[0]=D3D10_COLOR_WRITE_ENABLE_ALL;
    ready=ready && SUCCEEDED(g_dev10->CreateBlendState(&bd,&blend));
    HMODULE runtime=GetModuleHandleW(L"d3d10.dll");
    if(!runtime)runtime=LoadLibraryW(L"d3d10.dll");
    using Create=HRESULT(WINAPI*)(ID3D10Device*,D3D10_STATE_BLOCK_MASK*,ID3D10StateBlock**);
    using Mask=HRESULT(WINAPI*)(D3D10_STATE_BLOCK_MASK*);
    auto create=runtime?(Create)GetProcAddress(runtime,"D3D10CreateStateBlock"):nullptr;
    auto enable=runtime?(Mask)GetProcAddress(runtime,"D3D10StateBlockMaskEnableAll"):nullptr;
    D3D10_STATE_BLOCK_MASK mask{};
    ready=ready && create && enable && SUCCEEDED(enable(&mask)) && SUCCEEDED(create(g_dev10,&mask,&state));
    if(ready && models[10][0].count)LOG("vehicle repair: scene lighting probe %s",InitRepairLighting(compile)?"ready":"unavailable");
    LOG("reload-192: stock reload models %s",ready?"ready":"unavailable");
    return ready;
}
static bool Views(D3D10_TEXTURE2D_DESC& colorDesc,D3D10_TEXTURE2D_DESC& depthDesc) {
    g_eyeTex->GetDesc(&colorDesc);g_eyeLinTex->GetDesc(&depthDesc);
    if(color!=g_eyeTex || !target || !propDepth) {
        if(probeSceneColor){probeSceneColor->Release();probeSceneColor=nullptr;}
        probeFrame=UINT64_MAX;
        if(target){target->Release();target=nullptr;}
        if(propDepth){propDepth->Release();propDepth=nullptr;}
        if(color){color->Release();color=nullptr;}
        D3D10_TEXTURE2D_DESC privateDepth=colorDesc;
        privateDepth.Format=DXGI_FORMAT_D32_FLOAT;privateDepth.BindFlags=D3D10_BIND_DEPTH_STENCIL;
        privateDepth.MiscFlags=0;privateDepth.CPUAccessFlags=0;privateDepth.Usage=D3D10_USAGE_DEFAULT;
        ID3D10Texture2D* surface=nullptr;
        if(FAILED(g_dev10->CreateTexture2D(&privateDepth,nullptr,&surface)))return false;
        const HRESULT depthView=g_dev10->CreateDepthStencilView(surface,nullptr,&propDepth);
        surface->Release();
        if(FAILED(depthView)||FAILED(g_dev10->CreateRenderTargetView(g_eyeTex,nullptr,&target)))return false;
        color=g_eyeTex;color->AddRef();
        if(probeResult && (colorDesc.BindFlags&D3D10_BIND_SHADER_RESOURCE) && colorDesc.SampleDesc.Count==1)
            g_dev10->CreateShaderResourceView(color,nullptr,&probeSceneColor);
    }
    if(depth!=g_eyeLinTex || !scene) {
        if(scene){scene->Release();scene=nullptr;}
        if(depth){depth->Release();depth=nullptr;}
        if(FAILED(g_dev10->CreateShaderResourceView(g_eyeLinTex,nullptr,&scene)))return false;
        depth=g_eyeLinTex;depth->AddRef();
    }
    return true;
}
static bool Upload(const Params& values) {
    void* mapped=nullptr;
    if(FAILED(constants->Map(D3D10_MAP_WRITE_DISCARD,0,&mapped)))return false;
    memcpy(mapped,&values,sizeof values);constants->Unmap();
    return true;
}
static ID3D10ShaderResourceView* SampleRepairLight(const arms::ReloadRoundVisual* props,unsigned count,Params& values,uint32_t frame) {
    if(!probeSceneColor)return nullptr;
    for(unsigned i=0;i<count;++i) {
        if(props[i].kind!=10)continue;
        if(probeFrame==frame)return probeResult;
        memcpy(values.world,props[i].matrix,sizeof values.world);
        if(!Upload(values))return nullptr;
        ID3D10ShaderResourceView* unbound=nullptr;
        g_dev10->PSSetShaderResources(3,1,&unbound);
        g_dev10->OMSetRenderTargets(1,&probeTarget,nullptr);
        g_dev10->PSSetShaderResources(0,1,&scene);
        g_dev10->PSSetShaderResources(2,1,&probeSceneColor);
        D3D10_VIEWPORT pixel{0,0,1,1,0,1};g_dev10->RSSetViewports(1,&pixel);
        g_dev10->IASetInputLayout(nullptr);
        g_dev10->VSSetShader(probeVS);g_dev10->PSSetShader(probePS);
        g_dev10->Draw(3,0);
        g_dev10->PSSetShaderResources(2,1,&unbound);
        probeFrame=frame;
        return probeResult;
    }
    return nullptr;
}
static void Draw(const arms::ReloadRoundVisual* props,unsigned count,const float* vp,V3 eye,V3 forward,float farPlane,V3 light,uint32_t frame) {
    if(!count||!g_eyeTex||!g_eyeLinTex||!Init())return;
    D3D10_TEXTURE2D_DESC cd{},dd{};
    if(!Views(cd,dd))return;
    Params values{{},{},{eye.x,eye.y,eye.z,0},{forward.x,forward.y,forward.z,0},
        {float(cd.Width),float(cd.Height)},{float(dd.Width),float(dd.Height)},dlssfc2::LinearDepthScale(farPlane),{},
        {light.x,light.y,light.z,0}};
    if(light.x*light.x+light.y*light.y+light.z*light.z<.5f) {
        values.sun[0]=-.33f;values.sun[1]=.36f;values.sun[2]=.87f;
    }
    memcpy(values.viewProjection,vp,sizeof values.viewProjection);
    if(FAILED(state->Capture()))return;
    const UINT stride=sizeof(Vertex),offset=0;float factor[4]{};
    D3D10_VIEWPORT viewport{0,0,cd.Width,cd.Height,0,1};
    g_dev10->RSSetState(raster);
    g_dev10->OMSetBlendState(blend,factor,0xffffffff);
    g_dev10->IASetPrimitiveTopology(D3D10_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_dev10->GSSetShader(nullptr);
    g_dev10->PSSetSamplers(0,1,&sampler);
    g_dev10->VSSetConstantBuffers(0,1,&constants);g_dev10->PSSetConstantBuffers(0,1,&constants);
    auto* lightSample=SampleRepairLight(props,count,values,frame);
    g_dev10->ClearDepthStencilView(propDepth,D3D10_CLEAR_DEPTH,1,0);
    g_dev10->OMSetRenderTargets(1,&target,propDepth);
    g_dev10->PSSetShaderResources(0,1,&scene);
    g_dev10->PSSetShaderResources(3,1,&lightSample);
    g_dev10->RSSetViewports(1,&viewport);
    g_dev10->OMSetDepthStencilState(depthState,0);
    g_dev10->IASetInputLayout(layout);
    g_dev10->VSSetShader(vs);g_dev10->PSSetShader(ps);
    for(unsigned i=0;i<count;++i) {
        const auto kind=unsigned(props[i].kind);
        if(kind>=sizeof models/sizeof models[0] || !models[kind][0].count)continue;
        values.surface[0]=kind==2?.18f:.24f;
        values.surface[1]=kind==5?12.f:20.f;
        values.surface[2]=kind==13?3.f:kind==7||kind==11?1.f:0.f;
        memcpy(values.world,props[i].matrix,sizeof values.world);
        if(kind!=10 && kind!=12 && !Upload(values))break;
        for(unsigned material=0;material<3;++material) {
            const auto& part=models[kind][material];
            if (!part.count) continue;
            if(kind==12) {
                values.surface[2]=material==1 && shaftFinishReady ? 8.f : float(5+material);
                if(!Upload(values))break;
            }
            if(kind==10) {
                // Package order is the original plastic, chrome and selector.
                constexpr float strength[]{.10f,.38f,.24f};
                constexpr float focus[]{18.f,62.f,42.f};
                values.surface[0]=strength[material];values.surface[1]=focus[material];values.surface[2]=2.f+material;
                if(!Upload(values))break;
            }
            g_dev10->IASetVertexBuffers(0,1,&part.vertices,&stride,&offset);
            g_dev10->PSSetShaderResources(1,1,&part.albedo);
            g_dev10->Draw(part.count,0);
        }
    }
    state->Apply();state->ReleaseAllDeviceObjects();
}
// Physical loading takes ownership only after the same prop renderer used for
// the bolt has working shaders, draw state and all three mesh sections.
static bool PrepareCrossbowModel() {
    static bool attempted=false, meshReady=false;
    if(!crossbow_reload::Enabled())return false;
    if(!g_dev10) {
        crossbow_reload::SetModelReady(false);
        return false;
    }
    if(!attempted) {
        attempted=true;
        meshReady=Init() && LoadCrossbowModel();
        LOG("crossbow physical reload: bolt asset and draw state ready=%d",int(meshReady));
    }
    if(crossbow_reload::Active() && !arms::CrossbowPresentationEnabled())return false;
    D3D10_TEXTURE2D_DESC cd{},dd{};
    const bool ready=meshReady && g_eyeTex && g_eyeLinTex && Views(cd,dd);
    crossbow_reload::SetModelReady(ready);
    // Request depth discovery even with an empty clip and hidden HUD. Stock
    // reload remains available until the same world-depth view can draw the bolt.
    return arms::CrossbowPresentationEnabled() && meshReady && g_eyeTex && !g_eyeLinTex;
}
static unsigned ReadRepairProps(arms::ReloadRoundVisual* props,bool showTarget) {
    if (!arms::VehicleRepairRequested()) return 0;
    const bool ready=Init() && models[10][0].count && models[11][0].count;
    arms::SetVehicleRepairVisualReady(ready);
    arms::RepairVisual visual;
    if (!ready || !arms::ReadVehicleRepairVisual(visual)) return 0;
    using namespace fc2vr::vehicle_repair;
    auto matrix=[](arms::ReloadRoundVisual& out,int kind,Point x,Point y,Point z,Point p) {
        const float m[]{x.x,x.y,x.z,0,y.x,y.y,y.z,0,z.x,z.y,z.z,0,p.x,p.y,p.z,1};
        out.kind=kind;memcpy(out.matrix,m,sizeof m);
    };
    unsigned count=0;
    matrix(props[count++],10,visual.tool.x,visual.tool.y,visual.tool.z,visual.tool.tip);
    if(visual.extension.z>0) {
        // The lower end stays in the motor even at an oblique approach.
        const auto axis=visual.extension;
        const auto unit=[](Point v) {return v*(1.f/std::sqrt(Dot(v,v)));};
        const auto side=unit(Cross({0,1,0},axis));
        matrix(props[count++],13,side,unit(Cross(axis,side)),axis,visual.socket);
    }
    if(showTarget && !visual.seated && !visual.finished) {
        const auto normal=visual.socketNormal;
        matrix(props[count++],11,visual.ringRight,Cross(normal,visual.ringRight),normal,visual.socket+normal*.012f);
    }
    return count;
}
}
