#include "../src/common/eye_transfer.h"
#include "../src/common/dlss_region.h"
#include <cassert>
#include <climits>
#include <cstdio>
#include <random>

using fc2vr::presentation::VisibleEyeTransfer;

static void CheckDlss() {
    using namespace fc2vr::dlss;
    const Region full{0,0,2060,2400,0,0,3090,3600};
    const Region eyes[]={VisibleRegion(2060,2400,3090,3600,201,826,2164,2414),
                         VisibleRegion(2060,2400,3090,3600,725,826,2164,2414)};
    assert(eyes[0].dstX!=eyes[1].dstX && eyes[0].width==eyes[1].width);
    for (auto& p:eyes) {
        assert(p.outWidth*p.outHeight < 3090*3600*0.65);
        assert(p.width*3==p.outWidth*2 && p.height*3==p.outHeight*2);
    }
    StereoRegions layout;
    layout.select(full,eyes);
    layout.select(full,eyes);
    assert(layout.eyes[0]==eyes[0] && layout.eyes[1]==eyes[1]);
    const Region moved[]={eyes[1],eyes[1]};
    layout.select(full,moved);
    assert(layout.eyes[0]==full && layout.eyes[1]==full);
    layout.select(full,eyes);
    assert(layout.eyes[0]==full && layout.eyes[1]==full);
    assert(VisibleRegion(2060,2400,3090,3600,0,0,3090,3600)==full);
    assert(VisibleRegion(2060,2400,3090,3600,1,0,INT_MAX,50)==full);
    assert(VisibleRegion(2060,2400,3090,3600,-1,0,1000,2000)==full);
    assert(VisibleRegion(2060,2400,3090,3600,300,200,0,2250)==full);
    assert(VisibleRegion(2060,2400,2060,2400,0,0,1200,1500).width==2060);
    std::mt19937 rng(20261219);
    for(int i=0;i<100000;++i) {
        const unsigned w=600+rng()%4400, h=600+rng()%4400;
        const unsigned ow=i%2 ? w*2 : w+w/2, oh=i%3 ? h*2 : h+h/2;
        const unsigned x=rng()%ow, y=rng()%oh, dx=1+rng()%(ow-x),dy=1+rng()%(oh-y);
        const auto p=VisibleRegion(w,h,ow,oh,x,y,dx,dy);
        assert(p.x+p.width<=w && p.y+p.height<=h);
        assert(p.dstX+p.outWidth<=ow && p.dstY+p.outHeight<=oh);
        assert(p.x*ow==p.dstX*w && p.y*oh==p.dstY*h);
        assert(p.width*ow==p.outWidth*w && p.height*oh==p.outHeight*h);
        assert(!p.dstX || p.dstX+144<=x);
        assert(!p.dstY || p.dstY+144<=y);
        assert(p.dstX+p.outWidth==ow || p.dstX+p.outWidth>=x+dx+144);
        assert(p.dstY+p.outHeight==oh || p.dstY+p.outHeight>=y+dy+144);
    }
    puts("PASS: DLSS pixel phase, guard band, stable stereo history and 100000 subimages");
}

int main() {
    CheckDlss();
    // The two different submitted rects from the Quest simulator, at the
    // original render resolution, must stay at their original pixel offsets.
    for(int x : {201,725}) {
        auto b=VisibleEyeTransfer(3090,3600,{{x,826},{2164,2414}});
        assert(b && b.left+16<=unsigned(x) && b.right>=unsigned(x)+2180);
        assert(b.top+16<=826 && b.bottom>=3256);
        assert((b.right-b.left)*(b.bottom-b.top)<3090u*3600u/2);
    }
    // No clipping, tiny headroom, invalid extents, overflow and missing rect.
    assert(!VisibleEyeTransfer(100,100,{{0,0},{100,100}}));
    assert(!VisibleEyeTransfer(100,100,{{1,1},{98,98}}));
    assert(!VisibleEyeTransfer(0,100,{{0,0},{1,1}}));
    assert(!VisibleEyeTransfer(100,100,{}));
    assert(!VisibleEyeTransfer(100,100,{{-1,0},{10,10}}));
    assert(!VisibleEyeTransfer(100,100,{{0,0},{-1,10}}));
    assert(!VisibleEyeTransfer(100,100,{{70,99},{20,2}}));
    assert(!VisibleEyeTransfer(INT_MAX,100,{{INT_MAX-1,0},{40,10}}));
    assert(!VisibleEyeTransfer(100,100,{{0,1},{1,INT_MAX}}));
    auto edge=VisibleEyeTransfer(2003,1999,{{1990,1800},{13,199}});
    assert(edge && edge.right==2003 && edge.bottom==1999);
    std::mt19937 rng(20261212);
    for(int i=0;i<100000;++i) {
        const int w=1+rng()%8192,h=1+rng()%8192,x=rng()%w,y=rng()%h;
        const int dx=1+rng()%(w-x),dy=1+rng()%(h-y);
        auto b=VisibleEyeTransfer(w,h,{{x,y},{dx,dy}});
        if(!b) {
            assert(x<32 && y<32 && w-x-dx<32 && h-y-dy<32);
            continue;
        }
        assert(b.left<=unsigned(x) && b.top<=unsigned(y));
        assert(b.right>=unsigned(x+dx) && b.bottom>=unsigned(y+dy));
        assert(b.right<=unsigned(w) && b.bottom<=unsigned(h));
        assert(b.left%16==0 && b.top%16==0);
        assert(!b.left || b.left+16<=unsigned(x));
        assert(!b.top || b.top+16<=unsigned(y));
        assert(b.right==unsigned(w) || b.right>=unsigned(x+dx+16));
        assert(b.bottom==unsigned(h) || b.bottom>=unsigned(y+dy+16));
    }
    puts("PASS: asymmetric stereo, invalid bounds, full fallback, 100000 subimages");
}
