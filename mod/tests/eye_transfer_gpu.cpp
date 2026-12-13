// Standalone Win32 copy benchmark. Build with -ld3d11. This measures only
// texture traffic, without game rendering, device handoff or the compositor.
#include "../src/common/eye_transfer.h"
#define NOMINMAX
#include <d3d11.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <vector>
#include <wrl/client.h>
using Microsoft::WRL::ComPtr;
using fc2vr::presentation::VisibleEyeTransfer;

static void check(HRESULT hr) {
    if(FAILED(hr)) { std::fprintf(stderr,"D3D11 failure %08lx\n",hr);std::exit(1); }
}

int main() {
    constexpr int w=3090,h=3600;
    const XrRect2Di views[]={{{201,826},{2164,2414}},{{725,826},{2164,2414}}};
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    check(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,0,nullptr,0,
        D3D11_SDK_VERSION,&device,nullptr,&context));
    using Tex=ComPtr<ID3D11Texture2D>;
    Tex input[2],stage[2],output[2],read;
    std::vector<unsigned> data(w*h);
    auto pixel=[](int i,int eye){return 0xff000000u|((i*2654435761u+eye*3571u)&0xffffff);};
    D3D11_TEXTURE2D_DESC d{};
    d.Width=w;d.Height=h;d.ArraySize=d.MipLevels=d.SampleDesc.Count=1;
    d.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
    d.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
    for(int e=0;e<2;++e) {
        for(int i=0;i<w*h;++i)data[i]=pixel(i,e);
        D3D11_SUBRESOURCE_DATA init{data.data(),w*4,0};
        check(device->CreateTexture2D(&d,&init,&input[e]));
        check(device->CreateTexture2D(&d,nullptr,&stage[e]));
        check(device->CreateTexture2D(&d,nullptr,&output[e]));
        // Poison both intermediates before any full-image copy.
        for(auto* t:{stage[e].Get(),output[e].Get()}) {
            ComPtr<ID3D11RenderTargetView> rtv;check(device->CreateRenderTargetView(t,nullptr,&rtv));
            const float zero[4]={};
            context->ClearRenderTargetView(rtv.Get(),zero);
        }
    }
    d.Usage=D3D11_USAGE_STAGING;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;d.BindFlags=0;
    check(device->CreateTexture2D(&d,nullptr,&read));
    auto stereo=[&](bool partial) {
        for(int pass=0;pass<2;++pass)for(int e=0;e<2;++e) {
            auto* src=pass?stage[e].Get():input[e].Get();
            auto* dst=pass?output[e].Get():stage[e].Get();
            const auto area=VisibleEyeTransfer(w,h,views[e]);
            if(partial && area) {
                const D3D11_BOX box{area.left,area.top,0,area.right,area.bottom,1};
                context->CopySubresourceRegion(dst,0,box.left,box.top,0,src,0,&box);
            } else context->CopyResource(dst,src);
        }
    };
    stereo(true);
    unsigned copied=0;
    for(int e=0;e<2;++e) {
        context->CopyResource(read.Get(),output[e].Get());
        D3D11_MAPPED_SUBRESOURCE m{};
        check(context->Map(read.Get(),0,D3D11_MAP_READ,0,&m));
        auto b=VisibleEyeTransfer(w,h,views[e]);
        for(unsigned y=0;y<h;++y) {
            auto row=(const unsigned*)((const unsigned char*)m.pData+y*m.RowPitch);
            for(unsigned x=0;x<w;++x) {
                const bool inside=x>=b.left && y>=b.top && x<b.right && y<b.bottom;
                if(row[x]!=(inside?pixel(y*w+x,e):0))return 2;
                copied+=inside;
            }
        }
        context->Unmap(read.Get(),0);
    }
    std::printf("PASS both images, %d pixels checked, %u copied per stereo pass\n",2*w*h,copied);
    ComPtr<ID3D11Query> disjoint,start,stop;
    D3D11_QUERY_DESC q{D3D11_QUERY_TIMESTAMP_DISJOINT,0};check(device->CreateQuery(&q,&disjoint));
    q.Query=D3D11_QUERY_TIMESTAMP;check(device->CreateQuery(&q,&start));check(device->CreateQuery(&q,&stop));
    auto wait=[&](ID3D11Query* query,auto& out) {
        const auto deadline=GetTickCount64()+5000;
        HRESULT hr;
        while((hr=context->GetData(query,&out,sizeof out,0))==S_FALSE) {
            if(GetTickCount64()>deadline)std::exit(3);
            Sleep(0);
        }
        check(hr);
    };
    constexpr int frames=24;
    std::vector<double> timings[2];
    for(int block=0;block<48;++block) {
        bool partial=block%4==1 || block%4==2;
        context->Begin(disjoint.Get());context->End(start.Get());
        for(int i=0;i<frames;++i)stereo(partial);
        context->End(stop.Get());context->End(disjoint.Get());context->Flush();
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT info{};UINT64 a=0,b=0;
        wait(disjoint.Get(),info);wait(start.Get(),a);wait(stop.Get(),b);
        if(block>=8 && !info.Disjoint && info.Frequency && b>a)
            timings[partial].push_back((b-a)*1000.0/info.Frequency/frames);
    }
    for(int i=0;i<2;++i) {
        auto& v=timings[i];if(v.size()<10)return 4;
        std::sort(v.begin(),v.end());
        std::printf("%s %u blocks x %d frames, median %.5f ms, p95 %.5f ms\n",
            i?"rect":"full",unsigned(v.size()),frames,v[v.size()/2],v[(v.size()*95-1)/100]);
    }
}
