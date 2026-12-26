#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
namespace fc2vr::reset_height {
// Native standing eye origin above feet. Keep the live HMD delta separate.
inline float Target(float hipBelow,float thigh,float shin,float clearance){
    const float eye=hipBelow+.995f*(thigh+shin)+std::clamp(clearance,.06f,.23f);
    return eye>=1.5f && eye<=1.95f && thigh>.25f && shin>.25f ? eye : 0.f;
}
struct Lift {
    uintptr_t pawn=0,rig=0;
    double last=0;
    float value=0;
    float Step(uintptr_t p,uintptr_t r,double now,float target,float height){
        if(!p||!r||!(target>=1.5f&&target<=1.95f)||!(height>1.15f&&height<2.1f)||!std::isfinite(now)){
            *this={};return 0;
        }
        if(p!=pawn||r!=rig||now<last||now-last>250){
            pawn=p;rig=r;last=now;value=0;
        }
        // Limit upward recovery to 30 cm/s and avoid tracking animation bob.
        const float dt=float(std::min(now-last,50.))*.001f;
        last=now;
        const float error=std::clamp(target-height,0.f,.30f)-value;
        if(std::fabs(error)>.004f)value+=std::clamp(error*dt*5.f,-.30f*dt,.30f*dt);
        return value;
    }
};
}
