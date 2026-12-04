#pragma once
#include "hand_stabilizer.h"

namespace fc2vr::controllers {
enum class FitUse { Hand, Firearm };

// Persist the contact position in local grip axes and the hand rotation in local aim axes.
struct ControllerFit {
    XrVector3f offset{};
    XrQuaternionf rotation{0,0,0,1};
    bool adjusted=false;

    bool Valid() const {
        const float length=offset.x*offset.x+offset.y*offset.y+offset.z*offset.z;
        const float norm=rotation.x*rotation.x+rotation.y*rotation.y+rotation.z*rotation.z+rotation.w*rotation.w;
        return length<=.35f*.35f && std::fabs(norm-1.f)<.002f;
    }

    static ControllerFit Capture(const XrPosef& grip,const XrPosef& aim,
                                 const XrPosef& pinnedGrip,const XrPosef& pinnedAim) {
        const XrQuaternionf delta{pinnedGrip.position.x-grip.position.x,pinnedGrip.position.y-grip.position.y,
                                  pinnedGrip.position.z-grip.position.z,0};
        const auto local=Compose(Compose(Conjugate(grip.orientation),delta),grip.orientation);
        return {{local.x,local.y,local.z},Compose(Conjugate(aim.orientation),pinnedAim.orientation),true};
    }

    void Apply(XrPosef& grip,XrPosef& aim,FitUse use=FitUse::Hand) const {
        if (!adjusted) return;
        const auto rotate=[](XrQuaternionf q,XrVector3f v) {
            return Compose(Compose(q,{v.x,v.y,v.z,0}),Conjugate(q));
        };
        const auto move=rotate(grip.orientation,offset);
        if (use==FitUse::Firearm) {
            // Move the contact point and the aim origin together. The complete
            // tracked aim frame, including physical controller roll, drives the sights.
            grip.position={grip.position.x+move.x,grip.position.y+move.y,grip.position.z+move.z};
            aim.position={aim.position.x+move.x,aim.position.y+move.y,aim.position.z+move.z};
            return;
        }
        const auto turn=Compose(Compose(aim.orientation,rotation),Conjugate(aim.orientation));
        const auto ray=rotate(turn,{aim.position.x-grip.position.x,aim.position.y-grip.position.y,
                                    aim.position.z-grip.position.z});
        grip.position={grip.position.x+move.x,grip.position.y+move.y,grip.position.z+move.z};
        aim.position={grip.position.x+ray.x,grip.position.y+ray.y,grip.position.z+ray.z};
        aim.orientation=Compose(aim.orientation,rotation);
        grip.orientation=Compose(turn,grip.orientation);
    }
};
// A pin is an absolute pose in the current LOCAL reference space. Only an
// intentional release can commit it. Tracking interruptions require neutral.
struct FitPin {
    enum class Event { None, Started, Released };
    bool armed=false,held=false;
    XrPosef grip{},aim{};
    Event Update(bool tracked,float squeeze,float trigger,const XrPosef& shownGrip,const XrPosef& shownAim) {
        if (!tracked) { armed=held=false; return Event::None; }
        if (held && (squeeze<.35f || trigger<.35f)) {
            armed=held=false;
            return Event::Released;
        }
        if (squeeze<.25f && trigger<.25f) armed=true;
        if (armed && !held && squeeze>.65f && trigger>.65f) {
            grip=shownGrip; aim=shownAim; held=true;
            return Event::Started;
        }
        return Event::None;
    }
};
} // namespace fc2vr::controllers
