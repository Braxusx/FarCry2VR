#include "common/map_refine.h"
#include "gear_resource.h"
// Map Overhaul by jbebe, artwork only. Leave the native map, GPS, markers,
// material, animations, hand tracking and vehicle transforms in charge.
#include <atomic>
#include <string>
namespace map_alt {
using Microsoft::WRL::ComPtr;
using View=ID3D10ShaderResourceView;
using Bytes=std::vector<unsigned char>;
static std::atomic<bool> enabled{};
static void Enable(bool value) {
    if(enabled.exchange(value)!=value) LOG("map alternative: enabled=%d",int(value));
}
static bool Active(){return enabled.load();}

// FNV-1a of the middle 64x64 BC1 texels at sizes 1024 down to 64.
// Retail worlds.dat, worlds\worldN\mapcompass then levels\wN_b_2
// through wN_d_4 in reading order. Ignore other zooms and modded textures.
static constexpr unsigned signatures[][5]={
#include "map_fingerprints.inc"
};
static_assert(std::size(signatures)==20);
static int Identify(const D3D10_MAPPED_TEXTURE2D& pixels,unsigned level) {
    unsigned h=2166136261u;
    for(unsigned row=0;row<16;++row) {
        auto p=static_cast<const unsigned char*>(pixels.pData)+row*pixels.RowPitch;
        for(unsigned i=0;i<128;++i) h=(h^p[i])*16777619u;
    }
    for(int i=0;i<20;++i) if(signatures[i][level]==h)return i;
    return -1;
}

static Bytes Read(unsigned id,UINT size) {
    auto bytes=gear::Resource(id);
    if(bytes.size()<12 || memcmp(bytes.data(),"TBX\0",4))return {};
    unsigned offset=0;memcpy(&offset,bytes.data()+8,4);
    if(offset>256 || bytes.size()<offset+128+size*size/2)return {};
    auto dds=bytes.data()+offset;
    if(memcmp(dds,"DDS ",4)||memcmp(dds+12,&size,4)||memcmp(dds+16,&size,4)||memcmp(dds+84,"DXT1",4))return {};
    return {dds+128,dds+128+size*size/2};
}
struct Paper {
    Bytes sheet,overview;
    bool attempted{};
    void Load(int district) {
        if(attempted)return;
        attempted=true;
        sheet=Read(810+district*2,2048);
        overview=Read(811+district*2,1024);
    }
};
static Paper paper[2];
static ComPtr<View> MakeView(ID3D10Device* dev,int id,DXGI_FORMAT format,
                              fc2vr::paper::Refine* job=nullptr) {
    auto& page=paper[id/10];
    page.Load(id/10+1);
    int tile=id%10;
    const auto& source=tile?page.sheet:page.overview;
    if(source.empty())return {};
    // SDK sheet covers [660,4460] m, north up. A 1024 m sector spans
    // 551.88 pixels. Align to BC1 blocks, with the central tile centered.
    unsigned x=tile?196+552*((tile-1)%3):0;
    unsigned y=tile?196+552*((tile-1)/3):0;
    unsigned pitch=tile?4096:2048;
    D3D10_SUBRESOURCE_DATA init{source.data()+pitch*(y/4)+2*x,pitch,0};
    D3D10_TEXTURE2D_DESC desc{};
    desc.Width=desc.Height=tile?552:1024;
    if(job) {
        // Keep the ordinary alternative visible until both eyes can switch together.
        if(!job->Step(static_cast<const uint8_t*>(init.pSysMem),pitch,desc.Width,32))return {};
        desc.Width*=2;
        desc.Height*=2;
        init={job->pixels.data(),desc.Width*4,0};
        format=format==DXGI_FORMAT_BC1_UNORM_SRGB ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB
                                                  : DXGI_FORMAT_R8G8B8A8_UNORM;
    }
    desc.MipLevels=desc.ArraySize=desc.SampleDesc.Count=1;
    desc.Format=format;
    desc.Usage=D3D10_USAGE_IMMUTABLE;
    desc.BindFlags=D3D10_BIND_SHADER_RESOURCE;
    ComPtr<ID3D10Texture2D> tex;
    ComPtr<View> view;
    if(FAILED(dev->CreateTexture2D(&desc,&init,&tex)) ||
       FAILED(dev->CreateShaderResourceView(tex.Get(),nullptr,&view)))
        LOG("map alternative: could not create tile %d",id);
    return view;
}
struct Entry {
    ComPtr<View> original,replacement;
    ComPtr<ID3D10Texture2D> pending;
    unsigned frame{},level{},lastProbe{},mip{},offset{};
    bool queued{};
    int id=-1;
    DXGI_FORMAT format{};
    bool finished{};
};
static Entry entries[32];
// Bound scratch storage to one tile and work to one strip per stereo pair.
static void RefineVisible(ID3D10Device* dev,unsigned frame) {
    static fc2vr::paper::Refine job;
    static int current=-1;
    Entry* selected=nullptr;
    for(auto& e:entries) {
        if(!e.replacement || e.finished || frame-e.frame>2)continue;
        if(!selected || e.id==current)selected=&e;
    }
    if(!selected || current!=selected->id) {
        job={};
        current=selected?selected->id:-1;
    }
    if(!selected)return;
    auto view=MakeView(dev,current,selected->format,&job);
    if(job.next==(current%10?552:1024)) {
        if(view)selected->replacement=std::move(view);
        selected->finished=true;
        job={};
        current=-1;
    }
}
// A shader view may be reused after the engine changes the paper beneath it.
// Probe asynchronously and retain the refined tile only while its ID matches.
static void Probe(ID3D10Device* dev,Entry& e,unsigned frame) {
    ComPtr<ID3D10Resource> resource;
    e.original->GetResource(&resource);
    const UINT a=e.offset;
    D3D10_BOX box{a,a,0,a+64,a+64,1};
    dev->CopySubresourceRegion(e.pending.Get(),0,0,0,0,resource.Get(),e.mip,&box);
    e.queued=true;
    e.lastProbe=frame;
}
static Entry* Lookup(ID3D10Device* dev,View* view,unsigned frame,int mode) {
    Entry* oldest=&entries[0];
    for(auto& e:entries) {
        if(e.original.Get()==view) {
            const bool newFrame=e.frame!=frame;
            e.frame=frame;
            if(e.queued && newFrame) {
                D3D10_MAPPED_TEXTURE2D pixels{};
                HRESULT hr=e.pending->Map(0,D3D10_MAP_READ,D3D10_MAP_FLAG_DO_NOT_WAIT,&pixels);
                if(hr==DXGI_ERROR_WAS_STILL_DRAWING)return e.replacement?&e:nullptr;
                if(SUCCEEDED(hr)) {
                    const int id=Identify(pixels,e.level);
                    e.pending->Unmap(0);
                    if(e.id!=id) {
                        e.id=id;
                        e.finished=false;
                        e.replacement.Reset();
                        if(id>=0)e.replacement=MakeView(dev,id,e.format);
                    }
                }
                e.queued=false;
            }
            if(newFrame && !e.queued && frame-e.lastProbe>=
               (e.id<0?30u:fc2vr::paper::Matches(mode,e.id)?12u:2u))
                Probe(dev,e,frame);
            return e.replacement?&e:nullptr;
        }
        if(!e.original || e.frame<oldest->frame)oldest=&e;
    }
    D3D10_SHADER_RESOURCE_VIEW_DESC sd{};
    view->GetDesc(&sd);
    if(sd.ViewDimension!=D3D10_SRV_DIMENSION_TEXTURE2D ||
       (sd.Format!=DXGI_FORMAT_BC1_UNORM && sd.Format!=DXGI_FORMAT_BC1_UNORM_SRGB))return nullptr;
    ComPtr<ID3D10Resource> resource;
    view->GetResource(&resource);
    ComPtr<ID3D10Texture2D> tex;
    if(FAILED(resource.As(&tex)))return nullptr;
    D3D10_TEXTURE2D_DESC desc{};
    tex->GetDesc(&desc);
    if(desc.Width!=desc.Height || desc.Width<64 || desc.Width>1024 ||
       (desc.Width&(desc.Width-1)) || desc.ArraySize!=1 || desc.SampleDesc.Count!=1)return nullptr;
    // Queue a tiny readback once per candidate. Do not stall the eye pass.
    UINT mip=0,size=desc.Width;
    while(size>64 && mip+1<desc.MipLevels){++mip;size/=2;}
    unsigned level=0;
    while((1024u>>level)>size)++level;
    D3D10_TEXTURE2D_DESC st{};
    st.Width=st.Height=64;
    st.Format=sd.Format;
    st.MipLevels=st.ArraySize=st.SampleDesc.Count=1;
    st.Usage=D3D10_USAGE_STAGING;
    st.CPUAccessFlags=D3D10_CPU_ACCESS_READ;
    Entry e;
    if(FAILED(dev->CreateTexture2D(&st,nullptr,&e.pending)))return nullptr;
    e.original=view;e.frame=frame;e.level=level;e.format=sd.Format;
    e.offset=(size-64)/2;e.mip=mip;
    Probe(dev,e,frame);
    *oldest=std::move(e);
    return nullptr;
}
using Replay=void (STDMETHODCALLTYPE*)(ID3D10Device*,UINT,UINT,INT);
static bool Draw(ID3D10Device*,int,unsigned,UINT,UINT,INT,Replay);
// map.xbg uses the blank right page of ui/textures/hud/notebook.xbt for
// both the inset (96 indices) and the torn border (120). The printed layer
// is a separate BC1 material. Keep its native one-sided rendering.
static bool Notebook(ID3D10Device* dev,View* view,unsigned frame) {
    struct Check {
        ComPtr<View> view;
        ComPtr<ID3D10Texture2D> probe;
        unsigned frame=0;
        bool matches=false;
    };
    static Check cache[4];
    static unsigned cursor=0;
    if(!view)return false;
    for(auto& item:cache)if(item.view.Get()==view) {
        if(item.probe && frame!=item.frame) {
            D3D10_MAPPED_TEXTURE2D pixels{};
            const auto hr=item.probe->Map(0,D3D10_MAP_READ,D3D10_MAP_FLAG_DO_NOT_WAIT,&pixels);
            if(hr==DXGI_ERROR_WAS_STILL_DRAWING)return false;
            if(SUCCEEDED(hr)) {
                unsigned hash=2166136261u;
                for(unsigned y=0;y<16;++y) {
                    const auto row=static_cast<const unsigned char*>(pixels.pData)+y*pixels.RowPitch;
                    for(unsigned x=0;x<256;++x)hash=(hash^row[x])*16777619u;
                }
                item.probe->Unmap(0);
                item.matches=hash==0x0645a7bcu;
                LOG("map paper: BC3 fingerprint=%08x notebook=%d",hash,int(item.matches));
            }
            item.probe.Reset();
        }
        return item.matches;
    }
    D3D10_SHADER_RESOURCE_VIEW_DESC sd{};view->GetDesc(&sd);
    if(sd.ViewDimension!=D3D10_SRV_DIMENSION_TEXTURE2D || sd.Texture2D.MostDetailedMip ||
       (sd.Format!=DXGI_FORMAT_BC3_UNORM && sd.Format!=DXGI_FORMAT_BC3_UNORM_SRGB))return false;
    ComPtr<ID3D10Resource> resource;view->GetResource(&resource);
    ComPtr<ID3D10Texture2D> tex;
    if(FAILED(resource.As(&tex)))return false;
    D3D10_TEXTURE2D_DESC desc{};tex->GetDesc(&desc);
    if(desc.Width!=1024 || desc.Height!=1024 || desc.ArraySize!=1 || desc.SampleDesc.Count!=1)return false;
    desc.Width=desc.Height=64;desc.MipLevels=1;desc.BindFlags=desc.MiscFlags=0;
    desc.Usage=D3D10_USAGE_STAGING;desc.CPUAccessFlags=D3D10_CPU_ACCESS_READ;
    Check item;
    if(FAILED(dev->CreateTexture2D(&desc,nullptr,&item.probe)))return false;
    D3D10_BOX box{480,480,0,544,544,1};
    dev->CopySubresourceRegion(item.probe.Get(),0,0,0,0,tex.Get(),0,&box);
    item.view=view;item.frame=frame;
    cache[cursor++%4]=std::move(item);
    return false;
}
// Draw the reverse side separately. Two-sided culling alone lets the
// native paper pass depend on depth/stencil left by unrelated scenery.
static bool SolidBack(ID3D10Device* dev,int eye,UINT count,UINT start,INT base,Replay replay) {
    ComPtr<ID3D10RasterizerState> saved;
    dev->RSGetState(&saved);
    D3D10_RASTERIZER_DESC raster{};
    if(saved)saved->GetDesc(&raster);
    else {raster.FillMode=D3D10_FILL_SOLID;raster.CullMode=D3D10_CULL_BACK;raster.DepthClipEnable=TRUE;}
    if(raster.CullMode==D3D10_CULL_NONE)return false;
    raster.FrontCounterClockwise=!raster.FrontCounterClockwise;

    ComPtr<ID3D10BlendState> blend;
    ComPtr<ID3D10DepthStencilState> depth;
    FLOAT factors[4]{};UINT samples=0,ref=0;
    dev->OMGetBlendState(&blend,factors,&samples);
    dev->OMGetDepthStencilState(&depth,&ref);
    D3D10_BLEND_DESC op{};
    if(blend)blend->GetDesc(&op);
    else op.RenderTargetWriteMask[0]=D3D10_COLOR_WRITE_ENABLE_ALL;
    if(!(op.RenderTargetWriteMask[0]&7))return false;
    D3D10_DEPTH_STENCIL_DESC native{};
    if(depth)depth->GetDesc(&native);
    // Preserve the material's output channels and the notebook shader's
    // cutout around the ragged edge. Only the reverse face writes solid depth.
    D3D10_BLEND_DESC opaque{};
    opaque.SrcBlend=opaque.SrcBlendAlpha=D3D10_BLEND_ONE;
    opaque.DestBlend=opaque.DestBlendAlpha=D3D10_BLEND_ZERO;
    opaque.BlendOp=opaque.BlendOpAlpha=D3D10_BLEND_OP_ADD;
    for(unsigned i=0;i<8;++i)opaque.RenderTargetWriteMask[i]=blend?op.RenderTargetWriteMask[i]:D3D10_COLOR_WRITE_ENABLE_ALL;
    D3D10_DEPTH_STENCIL_DESC solid{};
    solid.DepthEnable=TRUE;solid.DepthWriteMask=D3D10_DEPTH_WRITE_MASK_ALL;
    solid.DepthFunc=D3D10_COMPARISON_LESS_EQUAL;
    solid.FrontFace=solid.BackFace={D3D10_STENCIL_OP_KEEP,D3D10_STENCIL_OP_KEEP,D3D10_STENCIL_OP_KEEP,D3D10_COMPARISON_ALWAYS};
    struct States {
        ID3D10Device* owner=nullptr;
        D3D10_RASTERIZER_DESC raster{};
        D3D10_BLEND_DESC blend{};
        ComPtr<ID3D10RasterizerState> reverse;
        ComPtr<ID3D10BlendState> opaque;
        ComPtr<ID3D10DepthStencilState> solid;
    };
    static States cache[2];
    auto& state=cache[count==120];
    if(state.owner!=dev || memcmp(&state.raster,&raster,sizeof raster) || memcmp(&state.blend,&opaque,sizeof opaque)) {
        States next;
        if(FAILED(dev->CreateRasterizerState(&raster,&next.reverse)) ||
           FAILED(dev->CreateBlendState(&opaque,&next.opaque)) ||
           FAILED(dev->CreateDepthStencilState(&solid,&next.solid)))return false;
        next.owner=dev;next.raster=raster;next.blend=opaque;
        state=std::move(next);
    }
    replay(dev,count,start,base);
    dev->RSSetState(state.reverse.Get());
    dev->OMSetBlendState(state.opaque.Get(),factors,samples);
    dev->OMSetDepthStencilState(state.solid.Get(),0);
    replay(dev,count,start,base);
    dev->OMSetDepthStencilState(depth.Get(),ref);
    dev->OMSetBlendState(blend.Get(),factors,samples);
    dev->RSSetState(saved.Get());
    static unsigned reported=0;
    const unsigned bit=1u<<(eye+(count==120?2:0));
    if(!(reported&bit)) {
        reported|=bit;
        LOG("map paper: solid reverse eye=%d indices=%u start=%u native blend=%d depth=%u write=%u stencil=%d",
            eye,count,start,int(op.BlendEnable[0]),unsigned(native.DepthFunc),unsigned(native.DepthWriteMask),int(native.StencilEnable));
    }
    return true;
}
// Covers the first prone transition even before the map strategy has
// been seen. A mesh count alone cannot identify a local paper surface.
static bool StowedPaper(ID3D10Device* dev,unsigned frame,UINT count){
    ComPtr<View> first;
    dev->PSGetShaderResources(0,1,&first);
    if(!first)return false;
    if(Notebook(dev,first.Get(),frame))return true;
    if(count!=96)return false;
    D3D10_SHADER_RESOURCE_VIEW_DESC desc{};
    first->GetDesc(&desc);
    if(desc.Format!=DXGI_FORMAT_BC1_UNORM && desc.Format!=DXGI_FORMAT_BC1_UNORM_SRGB)return false;
    auto* entry=Lookup(dev,first.Get(),frame,0);
    return entry && entry->id>=0;
}
static bool PaperDraw(ID3D10Device* dev,int eye,unsigned frame,UINT count,UINT start,INT base,Replay replay) {
    if(unsigned(eye)>1)return false;
    ComPtr<View> first;
    dev->PSGetShaderResources(0,1,&first);
    if(!Notebook(dev,first.Get(),frame))
        return count==96 && Active() && Draw(dev,eye,frame,count,start,base,replay);
    return SolidBack(dev,eye,count,start,base,replay);
}
static bool Draw(ID3D10Device* dev,int eye,unsigned frame,UINT count,UINT start,INT base,Replay replay) {
    // Stock map.xbg has two 96-index faces. Require an exact stock paper
    // fingerprint too. Only this draw gets the substitute, never its icons.
    if(unsigned(eye)>1)return false;
    static unsigned lastFrame=~0u;
    static int mode=-1;
    if(frame!=lastFrame) {
        lastFrame=frame;
        const int next=arms::PaperMapType();
        if(mode!=next) {
            mode=next;
            LOG("map alternative: native mode=%d (0 world, 1 local, 2 special)",mode);
            for(auto& e:entries)e.lastProbe=frame-30;
        }
        for(auto& e:entries)if(e.original && frame-e.frame>180)e=Entry{};
        RefineVisible(dev,frame);
    }
    View* resources[8]{};
    dev->PSGetShaderResources(0,std::size(resources),resources);
    bool drawn=false;
    for(UINT slot=0;slot<std::size(resources);++slot) {
        auto* original=resources[slot];
        if(!original)continue;
        if(auto* e=Lookup(dev,original,frame,mode)) {
            const bool use=fc2vr::paper::Matches(mode,e->id);
            static int last[2][8]{};
            static unsigned reports=0;
            const int key=1+e->id+20*(mode+1)+80*int(e->finished);
            if(last[eye][slot]!=key && reports<120) {
                last[eye][slot]=key;
                ++reports;
                LOG("map alternative: eye=%d mode=%d slot=%u district=%d sector=%d refined=%d %s",
                    eye,mode,slot,e->id/10+1,e->id%10,int(e->finished),use?"substitute":"native fallback");
            }
            if(!use)continue;
            dev->PSSetShaderResources(slot,1,e->replacement.GetAddressOf());
            drawn=true;
        }
    }
    if(drawn) {
        replay(dev,count,start,base);
        dev->PSSetShaderResources(0,std::size(resources),resources);
    }
    for(auto* resource:resources)if(resource)resource->Release();
    return drawn;
}
}
