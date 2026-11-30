#pragma once
#include "pose_frame.h"
#include <algorithm>

namespace fc2vr::swimming {
using namespace tracking;

enum class Mode { Land, Surface, Diving, Submerged };
inline Mode NativeMode(unsigned swimming,unsigned diving,unsigned submerged) {
    if(swimming!=1 || diving>1 || submerged>1) return Mode::Land;
    return submerged ? Mode::Submerged : diving ? Mode::Diving : Mode::Surface;
}

inline Vec3 UnitOrZero(Vec3 direction) {
    const float length=std::sqrt(DotProduct(direction,direction));
    return std::isfinite(length) && length>.0001f ? Scale(direction,1/length) : Vec3{};
}
inline Vec3 Heading(Vec3 gaze,Vec3 headsetRight) {
    if(std::hypot(gaze.x,gaze.z)>=.22f) return UnitOrZero({gaze.x,0,gaze.z});
    return UnitOrZero({headsetRight.z,0,-headsetRight.x});
}

struct Hand {
    Vec3 position{};
    bool tracked=false;
    std::uint64_t generation=0;
};

// A reach arms the stroke. A pull back or an outward breaststroke supplies
// propulsion. Moving the hands forward to recover does not apply thrust.
class Strokes {
    struct Arm {
        Vec3 previous{};
        std::uint64_t generation=0;
        bool valid=false,extended=false;
        float effort=0;
        std::int64_t surfacePowerTime=0;
    } arm[2]{};
    Vec3 previousForward{};
    std::int64_t sampleTime=0;
public:
    float Update(std::int64_t time,Vec3 eyes,Vec3 forward,const Hand (&hands)[2],bool surface=false) {
        if(time<=0) { *this={}; return 0; }
        if(!surface) for(auto& state:arm) state.surfacePowerTime=0;
        const Vec3 right{-forward.z,0,forward.x};
        const float dt=sampleTime && time>=sampleTime ? float(time-sampleTime)*1e-9f : 0;
        if(time==sampleTime) {
            for(int side=0;side<2;++side)
                if(!hands[side].tracked || hands[side].generation!=arm[side].generation) arm[side]={};
            return std::min(1.f,arm[0].effort+arm[1].effort);
        }
        const bool continuous=dt>=.002f && dt<=.08f && DotProduct(forward,previousForward)>.9945f;
        sampleTime=time;
        previousForward=forward;
        for(int side=0;side<2;++side) {
            auto& state=arm[side];
            const auto rel=Subtract(hands[side].position,eyes);
            const float reach=DotProduct(rel,rel);
            if(!hands[side].tracked || !std::isfinite(reach) || reach>1.3f || DotProduct(forward,forward)<.5f) {
                state={};
                continue;
            }
            const float forwardReach=DotProduct(rel,forward);
            const float outward=DotProduct(rel,right)*(side==0?-1.f:1.f);
            const bool inStrokeBand=rel.y>-.92f && rel.y<.23f;
            if(!continuous || !state.valid || state.generation!=hands[side].generation) {
                state={rel,hands[side].generation,true,inStrokeBand && forwardReach>.28f,0};
                continue;
            }
            const auto velocity=Scale(Subtract(rel,state.previous),1/dt);
            state.previous=rel;
            const float pull=-DotProduct(velocity,forward);
            const float sweep=DotProduct(velocity,right)*(side==0?-1.f:1.f);
            float effort=0;
            if(inStrokeBand && state.extended && forwardReach>-.22f && DotProduct(velocity,velocity)<49.f) {
                const float power=std::max(pull,forwardReach>.06f && outward>0 ? .72f*sweep : 0.f);
                effort=std::clamp((power-.28f)*.63f,0.f,1.f);
                if(surface && effort>.10f) state.surfacePowerTime=time;
            }
            if(!inStrokeBand || forwardReach<-.20f || outward>.72f) state.extended=false;
            else if(forwardReach>.28f && outward<.58f) state.extended=true;
            state.effort=std::max(effort,std::max(0.f,state.effort-5.5f*dt));
        }
        return std::min(1.f,arm[0].effort+arm[1].effort);
    }
    bool SurfacePower() const {
        // Carry a qualified pull through the next reach. The native speed
        // ramp handles acceleration and coast when paddling stops.
        constexpr std::int64_t recovery=650000000;
        for(const auto& state:arm)
            if(state.surfacePowerTime && sampleTime-state.surfacePowerTime<=recovery) return true;
        return false;
    }
};

struct Demand {
    Vec3 direction{};
    float effort=0;
};
inline Demand Steer(Vec3 gaze,Vec3 headsetRight,float side,float forward,float stroke,bool surfacePower=false) {
    if(!std::isfinite(side) || !std::isfinite(forward) || !std::isfinite(stroke)) return {};
    const float stick=std::hypot(side,forward);
    if(stick>.18f) {
        stroke=0;
        surfacePower=false; // intentional stick steering takes priority
    } else {
        side=forward=0;
        if(surfacePower) stroke=1;
    }
    if(stroke>0) forward=stroke;
    const float effort=std::clamp(std::max(stick>.18f?stick:0.f,stroke),0.f,1.f);
    if(effort==0) return {};
    const Vec3 heading=Heading(gaze,headsetRight);
    const Vec3 right{-heading.z,0,heading.x};
    // Surface strokes stay horizontal through ordinary looks at the water.
    // A deliberate downward gaze can still turn a surface stroke into a dive.
    const float up=std::clamp(gaze.y,-1.f,1.f);
    const float vertical=surfacePower ? -std::clamp((-up-.50f)/.50f,0.f,.94f)
        : std::copysign(std::clamp((std::fabs(up)-.20f)/.80f,0.f,.94f),up);
    const Vec3 eyed=Add(Scale(heading,std::sqrt(1-vertical*vertical)),{0,vertical,0});
    return {UnitOrZero(Add(Scale(eyed,forward),Scale(right,side))),effort};
}

inline float ChangeSpeed(float previous,float effort,float maximum,float rise,float fall,float dt) {
    if(!(maximum>0 && maximum<20 && rise>0 && rise<100 && fall>0 && fall<100 && dt>=0 && dt<=.1f))
        return 0;
    const float goal=maximum*effort;
    return std::clamp(previous+std::clamp(goal-previous,-fall*dt,rise*dt),0.f,maximum);
}
} // namespace fc2vr::swimming
