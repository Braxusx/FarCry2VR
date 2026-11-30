#pragma once
#include <cstdint>
#include <xmmintrin.h>

#if defined(__FAST_MATH__)
#error Geometry classification requires ordered, non-reassociated floating point.
#endif

namespace fc2vr::geometry_classify {
// COMISS, not a C++ comparison (which may become UCOMISS): quiet NaNs must
// still set the native invalid flag. Scalar operands let LLVM avoid clearing
// unused vector lanes before each comparison. No additional CPU ISA is used.
__forceinline bool Greater(float a,float b) {
#if defined(__GNUC__) && defined(__i386__)
    bool result;
    __asm__ volatile("comiss {%2, %1|%1, %2}" : "=@cca"(result) : "x"(a),"x"(b));
    return result;
#else
    return _mm_comigt_ss(_mm_set_ss(a),_mm_set_ss(b))!=0;
#endif
}
// GOG 365e40 / Steam 373f80. Keep the native three-state decision, refinement
// and early-outs. No planes, objects or results are cached. The native unroll
// uses different addition orders in lane 1 and the tail: preserve these and
// COMISS unordered behavior. Scalar temporaries avoid artificial upper-lane
// dependencies; the compiler may combine independent products within this
// one record. Never evaluate a later plane after the native early-out.
template<int Order>
inline bool Accumulate(const float* query,const float* plane,int& state) {
#if defined(__clang__)
#pragma clang fp contract(off)
#pragma clang fp reassociate(off)
#endif
    const float x=query[0]*plane[0],y=query[1]*plane[1],z=query[2]*plane[2];
    float sum;
    if constexpr(Order==0)sum=(x+y)+z;
    else if constexpr(Order==1)sum=(x+z)+y;
    else sum=(z+x)+y;
    const float distance=sum-plane[3];
    if(Greater(query[3],distance)) {
        if(Greater(0.f,distance))return true;
        // The surviving state is sticky: OR-ing per-plane 0/1 results is
        // equivalent to setting it once an intersecting plane is encountered.
        state=1;
    }
    return false;
}
// Adapter retains the native function for counts outside the signed domain.
__forceinline int Classify(const float* query,const float* planes,uint32_t count) {
    uint32_t i=0;int state=0;
    for(;i+4<=count;i+=4,planes+=16) {
        if(Accumulate<0>(query,planes,state))return 2;
        if(Accumulate<1>(query,planes+4,state))return 2;
        if(Accumulate<0>(query,planes+8,state))return 2;
        if(Accumulate<0>(query,planes+12,state))return 2;
    }
    for(;i<count;++i,planes+=4) {
        if(Accumulate<2>(query,planes,state))return 2;
    }
    return state;
}
constexpr uint32_t kFunctionRva=0x365e40,kCallRva=0x36606d;
using Native=int(__cdecl*)(const float*,const float*,uint32_t);
__forceinline int Dispatch(const float* query,const float* planes,uint32_t count,Native original) {
    if(count>0x7fffffffu)return original(query,planes,count);
    return Classify(query,planes,count);
}
constexpr unsigned kFunctionSize=514;
constexpr uint64_t kFunctionHash=0x87f428f1faa9c42dULL;
inline uint64_t CodeHash(const uint8_t* bytes,unsigned count) {
    uint64_t hash=14695981039346656037ULL;
    for(unsigned i=0;i<count;++i)hash=(hash^bytes[i])*1099511628211ULL;
    return hash;
}
} // namespace fc2vr::geometry_classify
