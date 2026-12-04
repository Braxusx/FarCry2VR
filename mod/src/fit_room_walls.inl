// Draw only the distant walls and floor. The close pixels come from Dunia's
// rendered eye, including the active campaign avatar and its complete animation.
namespace fit_room_walls {
using Microsoft::WRL::ComPtr;
struct Params {float right[4],up[4],back[4],eye[4],fov[4],depth[4],floor[4];};
static const char shader[]=R"hlsl(
Texture2D<float> scene:register(t0);
cbuffer Frame:register(b0){float4 right,up,back,eye,fov,depthMapping,ground;};
struct Pixel {float4 p:SV_Position;float2 uv:TEXCOORD;};
Pixel VS(uint n:SV_VertexID){
    float2 uv=float2((n<<1)&2,n&2);Pixel o;o.uv=uv;o.p=float4(uv*2-1,0,1);return o;
}
float4 PS(Pixel i):SV_Target {
    float2 ray=float2(lerp(fov.x,fov.y,i.uv.x),lerp(fov.z,fov.w,i.uv.y));
    float3 d=right.xyz*ray.x+up.xyz*ray.y-back.xyz;
    float3 p=eye.xyz;
    float3 low=float3(-2,-1.65,-2),high=float3(2,1.15,2);
    float3 bound=float3(d.x>0?high.x:low.x,d.y>0?high.y:low.y,d.z>0?high.z:low.z);
    float3 t=(bound-p)/(sign(d)*max(abs(d),.00001)+.0000001);
    float hit=max(.01,min(t.x,min(t.y,t.z)));
    float sceneDepth=scene.Load(int3(i.p.xy*depthMapping.xy,0))*depthMapping.z;
    // Reconstruct signed height above the template's collision plane in game units.
    // The terrain can sit closer than the avatar near the bottom of either eye.
    float clearance=ground.w+sceneDepth*dot(ground.xyz,float3(ray,-1));
    if(sceneDepth>0 && sceneDepth<min(1.9,max(hit,.9))*depthMapping.w
        && isfinite(sceneDepth) && clearance>.075*depthMapping.w)discard;
    float3 at=p+hit*d;
    bool horizontal=t.y<=min(t.x,t.z);
    float2 coord=horizontal?at.xz:(t.x<t.z?at.zy:at.xy);
    float2 cell=abs(frac(coord*2+.5)-.5)/max(fwidth(coord*2),.0001);
    float seam=1-saturate(min(cell.x,cell.y));
    float3 c=horizontal && d.y<0 ? float3(.29,.36,.36):float3(.46,.56,.56);
    c+=.018*cos(coord.x*3.1)+.025*(at.y+.5);
    c-=seam*.025;
    if(!horizontal) c+=float3(.045,.11,.105)*(1-smoothstep(.008,.022,abs(at.y+.67)));
    return float4(c,1);
}
)hlsl";
static bool Draw(const XrView& eye,const float* tan,XrVector3f center,const PoseFrame& frame,float farPlane) {
    if(!wrist_ammo::PrepareEye())return false;
    auto& g=wrist_ammo::gpu;
    static ComPtr<ID3D10VertexShader> vs;
    static ComPtr<ID3D10PixelShader> ps;
    static ComPtr<ID3D10Buffer> buffer;
    static ID3D10Device* owner=nullptr;
    if(owner!=g_dev10) {
        owner=g_dev10;vs.Reset();ps.Reset();buffer.Reset();
        static HMODULE dll=LoadLibraryW(L"d3dcompiler_47.dll");
        const auto compile=dll?(pD3DCompile)GetProcAddress(dll,"D3DCompile"):nullptr;
        ComPtr<ID3DBlob> v,p;
        D3D10_BUFFER_DESC desc{};desc.ByteWidth=sizeof(Params);desc.BindFlags=D3D10_BIND_CONSTANT_BUFFER;
        if(!compile || FAILED(compile(shader,sizeof(shader)-1,"calibration room",nullptr,nullptr,"VS","vs_4_0",0,0,&v,nullptr))
            || FAILED(compile(shader,sizeof(shader)-1,"calibration room",nullptr,nullptr,"PS","ps_4_0",0,0,&p,nullptr))
            || FAILED(g_dev10->CreateVertexShader(v->GetBufferPointer(),v->GetBufferSize(),&vs))
            || FAILED(g_dev10->CreatePixelShader(p->GetBufferPointer(),p->GetBufferSize(),&ps))
            || FAILED(g_dev10->CreateBuffer(&desc,nullptr,&buffer))) {LOG("controller calibration: room walls unavailable");return false;}
    }
    const float depthScale=dlssfc2::LinearDepthScale(farPlane,true);
    if(!buffer || depthScale<=0 || FAILED(g.saved->Capture()))return false;
    D3D10_TEXTURE2D_DESC color{},depth{};g_eyeTex->GetDesc(&color);g_eyeLinTex->GetDesc(&depth);
    const auto q=eye.pose.orientation;
    const auto r=QRot(q,{1,0,0}),u=QRot(q,{0,1,0}),b=QRot(q,{0,0,1});
    const auto pos=eye.pose.position;
    V3 floor{},normal{};
    arms::FitFloorPlane(&floor.x,&normal.x);
    const auto origin=frame.WorldPosition(ToV3(pos));
    const Params data{{r.x,r.y,r.z},{u.x,u.y,u.z},{b.x,b.y,b.z},{pos.x-center.x,pos.y-center.y,pos.z-center.z},
        {tan[0],tan[1],tan[2],tan[3]},{float(depth.Width)/color.Width,float(depth.Height)/color.Height,depthScale,frame.worldScale},
        {Dot(frame.WorldDirection(r),normal),Dot(frame.WorldDirection(u),normal),
         Dot(frame.WorldDirection(b),normal),Dot(origin-floor,normal)}};
    D3D10_VIEWPORT viewport{0,0,color.Width,color.Height,0,1};
    g_dev10->UpdateSubresource(buffer.Get(),0,nullptr,&data,0,0);
    g_dev10->OMSetRenderTargets(1,g.target.GetAddressOf(),nullptr);g_dev10->OMSetBlendState(nullptr,nullptr,UINT_MAX);
    g_dev10->OMSetDepthStencilState(g.noDepth.Get(),0);g_dev10->RSSetState(g.raster.Get());g_dev10->RSSetViewports(1,&viewport);
    g_dev10->IASetInputLayout(nullptr);g_dev10->IASetPrimitiveTopology(D3D10_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_dev10->VSSetShader(vs.Get());g_dev10->GSSetShader(nullptr);g_dev10->PSSetShader(ps.Get());
    g_dev10->PSSetConstantBuffers(0,1,buffer.GetAddressOf());g_dev10->PSSetShaderResources(0,1,g.scene.GetAddressOf());
    g_dev10->Draw(3,0);g.saved->Apply();g.saved->ReleaseAllDeviceObjects();
    return true;
}
}
