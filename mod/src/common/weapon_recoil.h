#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include "launcher_rig.h"
#include "late_pose.h"
#include "rifle_reload_rig.h"
#include "special_reload_rig.h"
#include "weapon_animation_audio.h"

namespace fc2vr::recoil {
enum class Motion { Sidearm, LongGun, Shotgun };

inline Motion ShotMotion(std::uint32_t key,int pellets=1) {
    if(pellets>1 || key==weapons::IthacaWeaponKey || key==special_reload::SpasHoldKey || key==0xc27eac88)
        return Motion::Shotgun;
    switch(key) {
    case 0x08c66af9: case 0x4e25cb7b: case 0x1caea95c: case 0x2fa6d47e: return Motion::Sidearm;
    default: return Motion::LongGun;
    }
}

// Single-shot pitch at the firing wrist, in degrees.
inline float Profile(std::uint32_t key, launchers::Rig launcher, special_reload::Kind special, Motion motion) {
    using launchers::Rig;
    using special_reload::Kind;
    if(special==Kind::Flame) return .8f;
    if(special==Kind::Dart) return 1.8f;
    if(special==Kind::Flare) return 3.8f;
    if(special==Kind::Pkm || special==Kind::M249) return 3.6f;
    if(motion==Motion::Shotgun || special==Kind::Spas) return 6.0f;
    if(launcher==Rig::Gustaf || launcher==Rig::RPG) return 5.8f;
    if(launcher==Rig::M79 || launcher==Rig::MGL) return 4.8f;
    switch(key) {
    case 0x08c66af9: return 3.0f; // silenced 6P9
    case 0x4e25cb7b: return 3.8f;  // Makarov
    case 0x1caea95c: return 5.0f;  // Star .45
    case 0x2fa6d47e: return 5.8f; // Desert Eagle
    case Mp5Key: case 0x3a634882: case 0x926f7164: return 2.8f;
    case M16Key: return 3.3f;
    case 0x003d369c: case 0x03c7fc2e: case 0x4d786da0: return 3.6f;
    case DragunovKey: case M1903Key: return 4.8f;
    case AS50Key: return 6.0f;
    default: return 3.5f;
    }
}

struct Pulse {
    // Keep overlapping shots independent so firing again during recovery
    // does not stop the motion already on screen.
    static constexpr unsigned capacity=16;
    double times[capacity]{};
    unsigned next=0,count=0;
    double firedAt=0;
    Motion motion=Motion::Sidearm;

    static float Duration(Motion kind) {
        return kind==Motion::Shotgun?285.f:kind==Motion::Sidearm?225.f:215.f;
    }
    bool Active(double now) const {
        return count && now>=firedAt && now-firedAt<Duration(motion);
    }
    static float Shape(float age,Motion kind) {
        if(age<0) return 0;
        if(kind==Motion::Sidearm) {
            if(age>=225.f) return 0;
            const auto ease=[](float t){return t*t*(3.f-2.f*t);};
            if(age<30.f) return ease(age/30.f);
            if(age<=48.f) return 1.f;
            return 1.f-ease((age-48.f)/177.f);
        }
        const float peak=kind==Motion::Shotgun?62.f:40.f;
        const float end=Duration(kind);
        if(age>=end) return 0;
        // Continuous velocity and acceleration at the start, apex and rest.
        const float t=age<peak?age/peak:(end-age)/(end-peak);
        return t*t*t*(10.f+t*(6.f*t-15.f));
    }
    float At(double now,float ceiling=1.45f) const {
        float gain=0;
        for(unsigned i=0;i<count;++i) {
            const float age=static_cast<float>(now-times[(next+capacity-1-i)%capacity]);
            if(age>=285.f) break;
            gain+=Shape(age,motion)*(1.f-gain/ceiling);
        }
        return gain;
    }
    void Shot(double now,Motion kind=Motion::Sidearm) {
        if(kind!=motion || now<firedAt) count=0;
        motion=kind;
        times[next]=firedAt=now;
        next=(next+1)%capacity;
        count=std::min(count+1,capacity);
    }
};

inline float Pitch(float profile,float gain,bool supported,bool sights) {
    const float brace=supported?.85f:1.f;
    const float sightDamp=sights?.85f:1.f;
    return std::min(7.0f,profile*gain*brace*sightDamp);
}
inline bool DrawRotation(presentation::Vec3 forward,presentation::Vec3 up,
                         presentation::Vec3 pivot,float pitch,presentation::Matrix& out) {
    using namespace tracking;
    if(!(pitch>0) || !std::isfinite(pitch) || !presentation::detail::Finite(pivot)) return false;
    // The weapon's own right axis stays correct when canted or aimed upward.
    Vec3 axis{forward.y*up.z-forward.z*up.y,forward.z*up.x-forward.x*up.z,forward.x*up.y-forward.y*up.x};
    const float lengthSquared=DotProduct(axis,axis);
    if(!(lengthSquared>=.01f) || !std::isfinite(lengthSquared)) return false;
    axis=Scale(axis,1.f/std::sqrt(lengthSquared));
    const float angle=pitch*.01745329252f,c=std::cos(angle),sn=std::sin(angle),t=1.f-c;
    const auto [x,y,z]=axis;
    auto m=presentation::Identity();
    m[0]=c+x*x*t; m[1]=x*y*t+z*sn; m[2]=x*z*t-y*sn;
    m[4]=y*x*t-z*sn; m[5]=c+y*y*t; m[6]=y*z*t+x*sn;
    m[8]=z*x*t+y*sn; m[9]=z*y*t-x*sn; m[10]=c+z*z*t;
    const auto rotated=Vec3{pivot.x*m[0]+pivot.y*m[4]+pivot.z*m[8],
        pivot.x*m[1]+pivot.y*m[5]+pivot.z*m[9],pivot.x*m[2]+pivot.y*m[6]+pivot.z*m[10]};
    const auto translation=Subtract(pivot,rotated);
    m[12]=translation.x;m[13]=translation.y;m[14]=translation.z;
    out=m;return true;
}

inline float RotationDegrees(const presentation::Matrix& m) {
    const float cosine=std::clamp((m[0]+m[5]+m[10]-1)*.5f,-1.f,1.f);
    return std::acos(cosine)*57.2957795f;
}

}
