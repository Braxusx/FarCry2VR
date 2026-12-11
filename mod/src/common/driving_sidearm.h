#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace fc2vr::driving_sidearm {
enum : unsigned { Held=1, Fire=2, Reload=4, TriggerNeutral=8 };

struct Sample {
    uintptr_t vehicle=0;
    double seconds=0;
    float grip=0, trigger=0, brake=0, speed=0;
    bool allowed=false, tracked=false, hip=false, reload=false, handbrake=false, speedValid=false;
};
struct Output {
    unsigned actions=0;
    float pedal=0;
    bool overridePedal=false, holdingSpeed=false;
};

// The target is signed forward road speed. Only the ordinary accelerator can
// be commanded; collision impulses, traction, braking and reverse stay native.
class Input {
    uintptr_t vehicle=0;
    bool held=false, gripReady=false, fireReady=false, reloadReady=false, fence=false;
    bool cruise=false;
    double last=0;
    float target=0, previousSpeed=0, integral=0;
public:
    bool WaitingForRelease() const { return fence; }
    void Interrupt() {
        fence=fence || held;
        held=gripReady=fireReady=reloadReady=cruise=false;
        vehicle=0; last=0;
    }
    void ObserveRelease(bool neutral) { if(!held && neutral) fence=false; }
    Output Update(const Sample& in) {
        if(vehicle!=in.vehicle) { Interrupt(); vehicle=in.vehicle; }
        const bool timed=std::isfinite(in.seconds) && in.seconds>0;
        const double dt=timed && last>0 ? in.seconds-last : 0;
        if(!in.allowed || !in.tracked || !in.vehicle || !timed || !std::isfinite(in.grip)
            || !std::isfinite(in.trigger) || !std::isfinite(in.brake) || dt<0 || dt>.20) {
            Interrupt();
            ObserveRelease(in.tracked && in.trigger<=.10f);
            return {0,0,fence,false};
        }
        last=in.seconds;
        if(in.grip<=.35f) { held=false; cruise=false; gripReady=true; }
        if(!held && in.trigger<=.10f) fence=false;
        if(!held && gripReady && in.grip>=.60f) {
            gripReady=false;
            if(in.hip) {
                held=true; fence=true;
                fireReady=in.trigger<=.10f; reloadReady=!in.reload;
                cruise=in.speedValid && std::isfinite(in.speed) && in.speed>=1.f && in.speed<=100.f;
                target=previousSpeed=in.speed;
                integral=std::clamp(in.trigger,0.f,.3f);
            }
        }
        if(!held) return {0,0,fence,false};
        if(in.trigger<=.10f) fireReady=true;
        if(!in.reload) reloadReady=true;
        unsigned flags=Held;
        if(in.trigger<=.10f) flags|=TriggerNeutral;
        if(fireReady && in.trigger>.55f) flags|=Fire;
        if(reloadReady && in.reload) flags|=Reload;
        // A brake command or a sharp loss of momentum cancels cruise until
        // the next draw. Never start pulling again after stopping at a wall.
        if(in.brake>.08f || in.handbrake || !in.speedValid || !std::isfinite(in.speed)
            || in.speed<.75f || in.speed<target*.55f
            || previousSpeed-in.speed>1.f+float(dt)*12.f) cruise=false;
        previousSpeed=in.speed;
        float pedal=0;
        if(cruise) {
            const float error=target-in.speed;
            integral=std::clamp(integral+error*float(dt)*.32f,0.f,.8f);
            if(error>-.3f) pedal=std::clamp(integral+error*.36f,0.f,1.f);
        }
        return {flags,pedal,true,cruise};
    }
};
}
