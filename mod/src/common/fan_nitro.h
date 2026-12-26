#pragma once
#include "vehicle_nitro.h"
#include <algorithm>
#include <cmath>
namespace fc2vr::fan {
struct Settings {
    bool enabled=false;
    int percent=50,seconds=10,cooldown=30;
    nitro::Activation mode{};
};
struct Burst {
    Settings cfg;
    nitro::Gesture gesture;
    uintptr_t driver=0;
    uint64_t inputAt=0,pending=0,start=0,end=0,ready=0,last=0;
    float target=0;
    bool notify=false;
    void Stop(uint64_t now){
        if(end>now)ready=now+1000ull*cfg.cooldown;
        driver=0;gesture={};pending=start=end=last=0;notify=false;
    }
    bool Input(uint64_t now,uintptr_t vehicle,float y){
        if(!cfg.enabled || !vehicle || driver!=vehicle || now-inputAt>250)Stop(now);
        if(!cfg.enabled || !vehicle)return false;
        driver=vehicle;inputAt=now;
        if(gesture.Update(now,true,y,cfg.mode) && now>=ready && !pending && !end)
            pending=now+nitro::RequestMs;
        bool cue=notify;notify=false;return cue;
    }
    bool Current(uint64_t now,uintptr_t vehicle)const{
        return driver && driver==vehicle && cfg.enabled && now-inputAt<=250 &&
            (pending ? now<pending : end && now<end+1000);
    }
    // Forward speed in m/s. Leave vertical motion, lateral slip, roll and yaw
    // to native physics. Smooth the pitch command on entry and recovery.
    bool Step(uint64_t now,float speed,float pitch,float rate,float& dv,float& dw){
        dv=dw=0;
        if(!Current(now,driver) || !std::isfinite(speed) || !std::isfinite(pitch) || !std::isfinite(rate)
            || speed< -1 || speed>45 || std::fabs(pitch)>.79f || std::fabs(rate)>2.5f)return false;
        if(pending){
            target=std::min(36.f,std::max(12.f,speed)*(1.f+.01f*cfg.percent));
            if(speed>=target)return false;
            pending=0;start=now;end=start+1000ull*cfg.seconds;
            ready=end+1000ull*cfg.cooldown;notify=true;
        }
        float dt=last?std::min(.05f,(now-last)*.001f):.011f;
        last=now;
        if(now<end)dv=std::clamp(target-speed,0.f,16.f*dt);
        // Reserve the last 350 ms for settling at zero pitch.
        const float fraction=std::clamp(now<end?float(now-start)/750.f:1.f-float(now-end)/650.f,0.f,1.f);
        const float desired=.0872664626f*fraction*fraction*(3-2*fraction);
        const float wanted=std::clamp(8.f*(desired-pitch),-.85f,.85f);
        dw=std::clamp(wanted-rate,-10.f*dt,10.f*dt);
        return true;
    }
};
}
