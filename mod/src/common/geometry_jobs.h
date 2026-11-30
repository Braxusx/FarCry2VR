#pragma once
#include <cstddef>
#include <cstdint>
#include "geometry_classify.h"

namespace fc2vr::geometry_jobs {
// Native job input, not a game entity. Both editions use 64-byte records.
// Keep input/output ownership, filtering, LOD distance, refinement and order.
struct Record {
    float sphere[4];
    float box[6];
    float distanceLimit;
    uint32_t idFlags;
    float distanceOrigin[3];
    uint32_t mask;
};
static_assert(sizeof(Record)==64 && offsetof(Record,mask)==0x3c);
using Refine=int(__cdecl*)(const float*,const float*,uint32_t);
using Boxes=int(__cdecl*)(const float*,const float*,const uint32_t*,uint32_t);
using ClipBox=bool(__thiscall*)(const void*,const float*);
struct Native {
    geometry_classify::Native classifier;
    Refine refine;
    Boxes boxes;
    ClipBox clipBox;
};

__forceinline bool SphereGroups(const Record& r,const float* planes,const uint32_t* counts,
                         uint32_t groups,bool refine,const Native& native) {
    for(uint32_t g=0;g<groups;++g) {
        const uint32_t count=counts[g];
        const int state=geometry_classify::Dispatch(r.sphere,planes,count,native.classifier);
        if(!state)return false;
        if(state==1 && refine && !native.refine(r.box,planes,count))return false;
        planes+=size_t(count)*4;
    }
    return true;
}

inline bool InRange(const Record& r,const float* position,float scale) {
    const __m128 x=_mm_sub_ss(_mm_load_ss(position),_mm_load_ss(r.distanceOrigin));
    const __m128 y=_mm_sub_ss(_mm_load_ss(position+1),_mm_load_ss(r.distanceOrigin+1));
    const __m128 z=_mm_sub_ss(_mm_load_ss(position+2),_mm_load_ss(r.distanceOrigin+2));
    const __m128 squared=_mm_add_ss(_mm_add_ss(_mm_mul_ss(x,x),_mm_mul_ss(y,y)),_mm_mul_ss(z,z));
    const __m128 distance=_mm_mul_ss(_mm_sqrt_ss(squared),_mm_set_ss(scale));
    return _mm_comigt_ss(_mm_load_ss(&r.distanceLimit),distance)!=0;
}
inline bool FrustumPlane(const Record& r,const float* planes) {
        const __m128 x=_mm_load_ss(r.sphere),y=_mm_load_ss(r.sphere+1),z=_mm_load_ss(r.sphere+2);
        const __m128 radius=_mm_load_ss(r.sphere+3);
        // Native order is (z*pz + y*py) + x*px, not the usual dot order.
        const __m128 zy=_mm_add_ss(_mm_mul_ss(_mm_load_ss(planes+2),z),_mm_mul_ss(_mm_load_ss(planes+1),y));
        const __m128 d=_mm_sub_ss(_mm_add_ss(zy,_mm_mul_ss(x,_mm_load_ss(planes))),_mm_load_ss(planes+3));
        return !_mm_comigt_ss(d,radius);
}
__forceinline bool InFrustum(const Record& r,const float* planes,unsigned count) {
    // Exactly six camera planes plus the native optional seventh. Short-circuit
    // in native order; do not read or evaluate a later plane after rejection.
    return FrustumPlane(r,planes) && FrustumPlane(r,planes+4)
        && FrustumPlane(r,planes+8) && FrustumPlane(r,planes+12)
        && FrustumPlane(r,planes+16) && FrustumPlane(r,planes+20)
        && (count==6 || FrustumPlane(r,planes+24));
}

// Called only at the two audited job dispatch sites. The original routines
// remain available; no job queues, worker limits or synchronization are changed.
// Query data stays in its native record instead of being copied to temporary
// sphere/box arrays for each object. No result/input cache crosses calls/eyes.
template<bool Clip>
__forceinline void Process(uint32_t* size,uint32_t* output,const void* camera,const float* position,
                    float scale,uint32_t sphereCount,uint32_t boxCount,const Record* spheres,
                    const Record* boxes,float /*native unused*/,const float* planes,
                    const uint32_t* counts,uint32_t groups,uint32_t refine,uint32_t mask,
                    const Native& native) {
    // Camera fields are needed only for a nonempty clipped list; empty jobs
    // must still accept null inputs just like the native functions.
    const float* frustum=nullptr;unsigned frustumCount=0;
    for(uint32_t i=0;i<sphereCount;++i) {
        const Record& r=spheres[i];
        if((r.mask&mask)!=r.mask)continue;
        if constexpr(Clip) {
            if(!frustum) {
                const auto* bytes=static_cast<const uint8_t*>(camera);
                frustum=reinterpret_cast<const float*>(bytes+0x70);
                frustumCount=6+(bytes[0x11c]!=0);
            }
            if(!InFrustum(r,frustum,frustumCount))continue;
        }
        if(!InRange(r,position,scale))continue;
        const uint32_t flags=r.idFlags;
        if((flags&0x40000000u) && !SphereGroups(r,planes,counts,groups,
            (refine&0xffu)!=0 && (flags&0x80000000u)!=0,native))continue;
        output[*size]=flags&0x3fffffffu;
        ++*size;
    }
    for(uint32_t i=0;i<boxCount;++i) {
        const Record& r=boxes[i];
        if((r.mask&mask)!=r.mask)continue;
        if constexpr(Clip) {if(!native.clipBox(camera,r.box))continue;}
        if(!native.boxes(r.box,planes,counts,groups))continue;
        output[*size]=r.idFlags&0x3fffffffu;
        ++*size;
    }
}
} // namespace fc2vr::geometry_jobs
