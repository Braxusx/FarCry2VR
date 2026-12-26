#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
namespace fc2vr::nitro {
struct LandLift {
    uint64_t start=0,last=0;
    float baseline=0,assist=0;
    bool cancelled=false;
    bool Step(uint64_t stamp,uint64_t now,float pitch,float rate,float& delta){
        delta=0;
        if(!stamp || now<stamp || now-stamp>=1800)return false;
        auto age=now-stamp;
        if(start!=stamp){
            start=stamp;last=0;baseline=pitch;assist=0;
            cancelled=age>150 || std::fabs(pitch)>.40f;
        }
        if(cancelled || (last && now-last>150) || !std::isfinite(pitch) || !std::isfinite(rate)
            || std::fabs(rate)>2.2f || std::fabs(pitch-baseline)>.38f){
            cancelled=true;return false;
        }
        const float dt=last?std::min(.04f,float(now-last)*.001f):.011f;
        last=now;
        // Return to the initial grade after one second, independent of burst length.
        const float t=std::clamp(age<1000?float(age)/280.f:1.f-float(age-1000)/400.f,0.f,1.f);
        const float envelope=t*t*(3.f-2.f*t);
        const float error=baseline+.0872664626f*envelope-pitch;
        // Compensate for sustained suspension resistance only after the rise.
        // Bleed off the extra command on overshoot and fade it out on return.
        if(age>=350 && age<1000 && error>.006f)
            assist=std::min(.65f,assist+45.f*error*dt);
        if(error<0)assist=std::max(0.f,assist+60.f*error*dt);
        const float speed=std::clamp(15.f*error+assist*envelope,-.85f,1.1f);
        const float limit=(age<1000 && error>0 ? 60.f : 13.f)*dt;
        delta=std::clamp(speed-rate,-limit,limit);
        return true;
    }
};
}
