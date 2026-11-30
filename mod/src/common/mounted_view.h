#pragma once
#include "pose_frame.h"

namespace fc2vr::tracking {
// Carry the headset view with the local rig through the native animation,
// then ease back to the live camera on either side of the handoff.
class MountedHandoffView {
    enum class Phase { None, Entering, SettleMounted, AwaitExit, Exiting, SettleFoot };
    GameBasis settled{},presented{};
    BodyOwner owner{};
    Vec3 root{};
    std::uint64_t rootSequence=0;
    double lastFrame=0,phaseAt=0;
    bool haveSettled=false,wasMounted=false;
    Phase phase=Phase::None;

    void SampleRoot(const BodyPose& body,double now,bool follow) {
        if(!OwnerFor(body,now).skeleton || body.sequence<=rootSequence) return;
        const Vec3 next{body.root[12],body.root[13],body.root[14]};
        if(!std::isfinite(next.x) || !std::isfinite(next.y) || !std::isfinite(next.z)) return;
        if(follow && rootSequence) {
            const auto step=Subtract(next,root);
            if(DotProduct(step,step)<1.25f*1.25f) settled.P=Add(settled.P,step);
        }
        root=next;rootSequence=body.sequence;
    }
public:
    bool Update(GameBasis& view,double now,const BodyPose& body,bool allowed,bool mounted,bool cinematic,bool entering) {
        if(!allowed || !body.skeleton || !body.graphics || !std::isfinite(now)) {*this={};return false;}
        if(!owner.Matches(body.skeleton,body.graphics) || now<lastFrame || now-lastFrame>250) {
            *this={};owner={body.skeleton,body.graphics};
        }
        lastFrame=now;
        if(wasMounted && !mounted && haveSettled) {
            settled=presented;phase=Phase::AwaitExit;phaseAt=now;
        } else if(mounted) {
            if(phase==Phase::Entering) {phase=Phase::SettleMounted;phaseAt=now;}
            else if(phase!=Phase::SettleMounted) phase=Phase::None;
        } else if(phase==Phase::None && haveSettled && entering && cinematic) {
            phase=Phase::Entering;phaseAt=now;
        }
        wasMounted=mounted;

        if(phase==Phase::AwaitExit && cinematic) {phase=Phase::Exiting;phaseAt=now;}
        else if((phase==Phase::AwaitExit && now-phaseAt>=100)
                || (phase==Phase::Exiting && !cinematic) || (phase==Phase::Entering && !cinematic)) {
            phase=Phase::SettleFoot;phaseAt=now;
        } else if((phase==Phase::Entering && (!entering || now-phaseAt>=1100))
                || (phase==Phase::Exiting && now-phaseAt>=1100) || (phase==Phase::SettleFoot && cinematic)) {
            phase=Phase::None;haveSettled=false;
        }

        if(phase!=Phase::None) {
            SampleRoot(body,now,true);
            if(phase!=Phase::SettleMounted && phase!=Phase::SettleFoot) {
                view=presented=settled;return true;
            }
            constexpr double settleMs=220;
            const float t=float((now-phaseAt)/settleMs);
            if(t<1) {
                const float blend=t*t*(3-2*t);
                view.P=Add(settled.P,Scale(Subtract(view.P,settled.P),blend));
                const float from=std::atan2(settled.F.y,settled.F.x),to=std::atan2(view.F.y,view.F.x);
                const float yaw=from+blend*std::remainder(to-from,6.28318531f);
                view.F={std::cos(yaw),std::sin(yaw),0};view.R={view.F.y,-view.F.x,0};
                presented=view;
                return true;
            }
            phase=Phase::None;
        }
        if(!cinematic) {
            settled=presented=view;haveSettled=true;
            SampleRoot(body,now,false);
        }
        return false;
    }
};
// A mounted gun's native camera rises/falls with its barrel. Keep the VR eye
// height chosen on entry relative to the native character root instead.
// The render camera is not an identity key: recoil changes it independently.
// Only presentation Z changes: yaw/traverse, vehicle translation, tracked head
// movement, the native camera and ballistic origin retain their own authority.
class MountedViewHeight {
    std::uintptr_t skeleton=0,graphics=0,weapon=0;
    float height=0,rootZ=0;
    double last=0;
    bool have=false;
public:
    bool Update(GameBasis& view,const BodyPose& body,double now,bool mounted,
                bool paused,std::uintptr_t heldWeapon) {
        if(!mounted && !paused) { *this={};return false; }
        if(!std::isfinite(now) || (have && (now<last || now-last>1000))) *this={};
        // Pausing may stop native hierarchy publication entirely. Retain the
        // established mount without sampling a stale or unrelated body.
        if(paused && !mounted && have && heldWeapon==weapon && std::isfinite(view.P.z)) {
            last=now;view.P.z=rootZ+height;return true;
        }
        if(!body.valid || !body.skeleton || !body.graphics || !heldWeapon
            || !std::isfinite(now) || !std::isfinite(body.timeMs)
            || now<body.timeMs || now-body.timeMs>250
            || !std::isfinite(body.root[14]) || !std::isfinite(view.P.z)) {
            // A short publication gap must not flicker to the recoiling native
            // camera. Do not refresh last here: truly stale data still expires.
            if(have && heldWeapon==weapon && std::isfinite(now) && now>=last
                && now-last<=250 && std::isfinite(view.P.z)) {
                view.P.z=rootZ+height;return true;
            }
            return false;
        }
        const bool same=have && skeleton==body.skeleton && graphics==body.graphics && weapon==heldWeapon
            && std::fabs(body.root[14]-rootZ)<2;
        if(!same) {
            *this={};
            if(!mounted) return false;
            const float offset=view.P.z-body.root[14];
            if(!std::isfinite(offset) || std::fabs(offset)>3) return false;
            skeleton=body.skeleton;graphics=body.graphics;weapon=heldWeapon;height=offset;have=true;
        }
        last=now;rootZ=body.root[14];view.P.z=rootZ+height;return true;
    }
};
}
