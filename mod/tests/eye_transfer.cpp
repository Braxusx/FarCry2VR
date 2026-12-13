#include "../src/common/eye_transfer.h"
#include <cassert>
#include <climits>
#include <cstdio>
#include <random>

using fc2vr::presentation::VisibleEyeTransfer;

int main() {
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
