#pragma once
#include <openxr/openxr.h>

namespace fc2vr::presentation {
// Copy at the original coordinates. Keep edge samples for compositor filtering
// and round outwards to tile boundaries. The renderer still sees all overscan.
struct EyeTransfer {
    unsigned left=0,top=0,right=0,bottom=0;
    explicit operator bool() const { return right>left && bottom>top; }
};
inline EyeTransfer VisibleEyeTransfer(int width,int height,const XrRect2Di& rect) {
    const int x=rect.offset.x,y=rect.offset.y,w=rect.extent.width,h=rect.extent.height;
    if(x<0 || y<0 || w<=0 || h<=0 || width<=x || height<=y || w>width-x || h>height-y)return {};
    constexpr unsigned pad=16;
    const auto low=[](unsigned n){ return n>pad ? (n-pad)&~15u : 0u; };
    const auto high=[](unsigned n,unsigned limit){
        const auto edge=(n+pad+15u)&~15u;
        return edge<limit ? edge : limit;
    };
    EyeTransfer box{low(x),low(y),high(x+w,width),high(y+h,height)};
    if(!box.left && !box.top && box.right==unsigned(width) && box.bottom==unsigned(height))return {};
    return box;
}
}
