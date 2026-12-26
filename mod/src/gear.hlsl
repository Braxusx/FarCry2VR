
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
}