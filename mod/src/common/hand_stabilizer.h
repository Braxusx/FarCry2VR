#pragma once
#include "pose_frame.h"
#include <openxr/openxr.h>
#include <algorithm>

namespace fc2vr::controllers {
inline XrQuaternionf Compose(XrQuaternionf a, XrQuaternionf b) {
    return {a.w*b.x+a.x*b.w+a.y*b.z-a.z*b.y, a.w*b.y-a.x*b.z+a.y*b.w+a.z*b.x,
            a.w*b.z+a.x*b.y-a.y*b.x+a.z*b.w, a.w*b.w-a.x*b.x-a.y*b.y-a.z*b.z};
}
inline XrQuaternionf Conjugate(XrQuaternionf q) { return {-q.x,-q.y,-q.z,q.w}; }

// Before filtering a hand in LOCAL space, advance the filter by the part of the
// tracked head motion also present in the hand measurement. The nearest point
// on this segment keeps a planted controller fixed during a head-only turn.
// Position and orientation are independent: a wrist can rotate in place.
inline void CarryHandMotion(tracking::Vec3& position, XrQuaternionf& orientation,
                            const XrPosef& oldHead, const XrPosef& newHead, const XrPosef& hand) {
    using namespace tracking;
    const XrQuaternionf turn=Compose(newHead.orientation,Conjugate(oldHead.orientation));
    const Vec3 offset=Subtract(position,{oldHead.position.x,oldHead.position.y,oldHead.position.z});
    const auto rotated=Compose(Compose(turn,{offset.x,offset.y,offset.z,0}),Conjugate(turn));
    const Vec3 carried{newHead.position.x+rotated.x,newHead.position.y+rotated.y,newHead.position.z+rotated.z};
    const Vec3 travel=Subtract(carried,position);
    const Vec3 measured=Subtract({hand.position.x,hand.position.y,hand.position.z},position);
    const float length2=DotProduct(travel,travel);
    if(length2>1.e-12f) {
        const float fraction=std::clamp(DotProduct(measured,travel)/length2,0.f,1.f);
        position=Add(position,Scale(travel,fraction));
    }

    // Project onto the short quaternion chord and normalize. Align signs first
    // because q and -q describe the same controller orientation.
    const auto dot=[](XrQuaternionf a,XrQuaternionf b){return a.x*b.x+a.y*b.y+a.z*b.z+a.w*b.w;};
    const auto change=[&](XrQuaternionf to) {
        const float sign=dot(orientation,to)<0.f?-1.f:1.f;
        return XrQuaternionf{to.x*sign-orientation.x,to.y*sign-orientation.y,
                             to.z*sign-orientation.z,to.w*sign-orientation.w};
    };
    const auto arc=change(Compose(turn,orientation));
    const float arc2=dot(arc,arc);
    if(arc2>1.e-12f) {
        const float fraction=std::clamp(dot(change(hand.orientation),arc)/arc2,0.f,1.f);
        const XrQuaternionf q{orientation.x+arc.x*fraction,orientation.y+arc.y*fraction,
                              orientation.z+arc.z*fraction,orientation.w+arc.w*fraction};
        const float scale=1.f/std::sqrt(dot(q,q));
        orientation={q.x*scale,q.y*scale,q.z*scale,q.w*scale};
    }
}
} // namespace fc2vr::controllers
