#pragma once
#include "native_pistol_pose.h"

namespace fc2vr::crossbow_loading {
using namespace presentation;
using namespace tracking;
inline constexpr float GripToCenter=.14f;
inline NativePistolPose GripPose(const NativePistolPose& fingers) {
    auto out=fingers;
    // Arrow mesh +Y is its nose. Wrist +X points towards the knuckles.
    // Pinch behind the shaft, near the fletching, so the tail clears the
    // wrist instead of running back through the forearm. Mesh origin is
    // its midpoint, 14 cm ahead of that pinch in the +Y direction.
    out.wrist={0,-1,0,0, 1,0,0,0, 0,0,1,0, .121f+GripToCenter,.032f,-.040f,1};
    return out;
}
// Distances are in controller space, measured from the seated prop's center.
inline constexpr float DrawTravel=.18f;
struct Contact {float guide=0,along=0;bool onRail=false;};
inline Matrix GuidePose(const Matrix& held,const Matrix& rail,float amount) {
    auto target=rail;
    for(unsigned i=12;i<15;++i)target[i]=held[i];
    auto result=hold_detail::Blend(held,target,amount);
    // Rotate around the fingers, not the center of the long bolt.
    for(unsigned i=0;i<3;++i)result[12+i]=held[12+i]+(result[4+i]-held[4+i])*GripToCenter;
    return result;
}
inline Contact RailContact(const Matrix& held,const Matrix& rail,float scale) {
    if(!detail::Rigid(held)||!detail::Rigid(rail)||!std::isfinite(scale)||scale<=0)return {};
    const Vec3 axis{rail[4],rail[5],rail[6]},bolt{held[4],held[5],held[6]};
    const float alignment=DotProduct(axis,bolt);
    if(alignment<.5f)return {}; // never accept tail-first or sideways insertion
    const Vec3 delta{(held[12]-rail[12])/scale,(held[13]-rail[13])/scale,(held[14]-rail[14])/scale};
    const float along=DotProduct(delta,axis);
    const auto radial=Subtract(delta,Scale(axis,along));
    const float across=std::sqrt(DotProduct(radial,radial));
    if(along<-.09f || along>.38f || across>.15f)return {};
    return {GripEase((.15f-across)/.09f),along,true};
}
struct Seating {
    uint64_t lastSample=0,lastObserved=0;
    float progress=0,front=DrawTravel;
    bool docked=false;
    void CancelContact(){lastSample=lastObserved=0;progress=0;front=DrawTravel;docked=false;}
    bool Sample(bool holding,Contact contact,uint64_t sequence,uint64_t now) {
        if(!holding || !contact.onRail || !sequence){CancelContact();return false;}
        if(lastSample && (sequence<lastSample || now<lastObserved || now-lastObserved>120))CancelContact();
        if(sequence==lastSample)return false;
        lastSample=sequence;lastObserved=now;
        if(!docked) {
            // The rendered IK wrist can stop short of the physical controller.
            docked=contact.along>=.12f && contact.guide>.3f;
            if(docked)front=std::min(contact.along,DrawTravel);
            return false;
        }
        progress=std::clamp(1.f-contact.along/front,0.f,1.f);
        return contact.along<=.016f;
    }
};
}
