#pragma once
#include <cstdint>
#include <numeric>

namespace fc2vr::dlss {
// World rendering and guide generation still use the full symmetric frustum.
// Only reconstruct the area the compositor can display, plus temporal context.
// Trim whole groups of input and output pixels to keep scale and pixel phase.
struct Region {
    unsigned x, y, width, height;                 // source
    unsigned dstX, dstY, outWidth, outHeight;    // original swapchain coordinates
    bool operator==(const Region& r) const {
        return x==r.x && y==r.y && width==r.width && height==r.height &&
               dstX==r.dstX && dstY==r.dstY && outWidth==r.outWidth && outHeight==r.outHeight;
    }
};
inline Region VisibleRegion(unsigned w,unsigned h,unsigned ow,unsigned oh,
                            int x,int y,int width,int height) {
    const Region full{0,0,w,h,0,0,ow,oh};
    if(!w || !h || w>=ow || h>=oh || ow>16384 || oh>16384 ||
       x<0 || y<0 || width<=0 || height<=0 || unsigned(x)>=ow || unsigned(y)>=oh ||
       unsigned(width)>ow-x || unsigned(height)>oh-y) return full;
    struct Margin { unsigned in, out; };
    auto trim=[](unsigned in,unsigned out,unsigned margin) -> Margin {
        constexpr unsigned border=144; // output pixels beyond each visible edge
        const unsigned divisor=std::gcd(in,out);
        const unsigned step=std::lcm(8u,in/divisor);
        const unsigned scaled=unsigned(uint64_t(step)*out/in);
        const unsigned n=margin>border ? (margin-border)/scaled : 0;
        return {n*step,n*scaled};
    };
    const auto l=trim(w,ow,x), r=trim(w,ow,ow-x-width);
    const auto t=trim(h,oh,y), b=trim(h,oh,oh-y-height);
    const Region region{l.in,t.in,w-l.in-r.in,h-t.in-b.in,
                        l.out,t.out,ow-l.out-r.out,oh-t.out-b.out};
    if(region.width<512 || region.height<512 || region.outWidth*region.outHeight>ow*oh*0.90)
        return full;
    return region;
}
// History is valid only with a fixed origin. If the layout changes, switch
// both eyes back to the original full frame for the remainder of the session.
struct StereoRegions {
    Region eyes[2]{};
    void select(Region full,const Region (&next)[2]) {
        const bool first=!eyes[0].width;
        const bool stable=first || (eyes[0]==next[0] && eyes[1]==next[1]);
        const bool use=stable && !(next[0]==full) && !(next[1]==full);
        for(int i=0;i<2;++i) eyes[i]=use ? next[i] : full;
    }
};
}
