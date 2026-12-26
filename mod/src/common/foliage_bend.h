#pragma once
#include <cstdint>
#include <cmath>
namespace foliage_bend {
inline uint64_t snapshot(uint32_t handle,uint32_t now,bool active){
    return (uint64_t(now)<<32) | (handle & ~1u) | unsigned(active);
}
inline int mode(uint64_t state,uint32_t actor,uint32_t now){
    if(!actor || (actor & 1u) || (uint32_t(state)&~1u)!=actor ||
       uint32_t(now-uint32_t(state>>32))>200u) return -1;
    return int(state&1);
}
// Only gate the local actor's RealTree response. Large crowns can still
// overlap the reduced player sphere well outside the blade's reach.
inline bool outside(int mode,float r,float x,float y){
    return mode==1 && r>0 && r<=3 && std::isfinite(x) && std::isfinite(y)
        && x*x+y*y > r*r*.0625f;
}
inline float radius(int mode,float r){
    return mode==1 && r>0.f && r<=3.f ? r*.25f : r;
}
}
