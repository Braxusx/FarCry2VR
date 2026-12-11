#pragma once
#include "pose_frame.h"
#include <algorithm>

namespace fc2vr::tracking {
// A collision support supplies the boat or platform transform independently
// of the operator and the rotating gun. The HMD pose is added after this frame.
struct MountSupport {
    Vec3 position{};
    float yaw=0;
    uint64_t id=0;
    uintptr_t pawn=0;
    uint64_t generation=0;
    bool rail=false;
    float gunnerFloorZ=0;
    uint32_t rigRoot=0;

    bool RoverRail() const { return rail && rigRoot==0x114917f3; }
};

enum class MountTransfer { None, Enter, Exit };

inline bool SameMountCarrier(const MountSupport& a,const MountSupport& b) {
    const auto finite=[](const MountSupport& s) {
        return std::isfinite(s.position.x) && std::isfinite(s.position.y)
            && std::isfinite(s.position.z) && std::isfinite(s.yaw);
    };
    return a.id && a.id==b.id && a.pawn==b.pawn && a.generation==b.generation && finite(a) && finite(b);
}
inline Vec3 RotateMountYaw(Vec3 v,float angle) {
    const float c=std::cos(angle),s=std::sin(angle);
    return {c*v.x-s*v.y,s*v.x+c*v.y,v.z};
}
inline Vec3 MountCarrierPoint(Vec3 point,const MountSupport& a,const MountSupport& b) {
    return Add(b.position,RotateMountYaw(Subtract(point,a.position),b.yaw-a.yaw));
}

// Keep the last playable reference during the native animation. When control
// returns, ease out its difference from the live camera. This carries current
// player and carrier movement through the handoff instead of replaying the
// scripted camera path. Live XR head poses are composed afterwards.
class MountedHandoffView {
    GameBasis settled{},shown{};
    MountSupport carrier{};
    BodyOwner owner{};
    Vec3 releaseOffset{};
    float releaseYaw=0;
    double lastFrame=0,exitEdge=0,releaseAt=0,releaseMs=0;
    double coverAt=0,cutAt=-1;
    float cover=0;
    bool have=false,wasMounted=false,held=false,exiting=false,covering=false;
public:
    float Cover() const { return cover; }
    bool Update(GameBasis& view,double now,BodyOwner body,bool allowed,bool mounted,MountTransfer transition,
                const MountSupport& support) {
        if(!allowed || !body.skeleton || !body.graphics || !std::isfinite(now)) {*this={};return false;}
        if(!owner.Matches(body.skeleton,body.graphics) || now<lastFrame || now-lastFrame>250) {
            *this={};owner=body;
        }
        lastFrame=now;cover=0;
        if(wasMounted && !mounted) exitEdge=now+40;
        if(mounted)exitEdge=0;
        wasMounted=mounted;
        if(transition!=MountTransfer::None || (exitEdge && now<exitEdge)) {
            if(!have)return false;
            view=settled;
            if(SameMountCarrier(carrier,support)) {
                const float turn=support.yaw-carrier.yaw;
                view.P=MountCarrierPoint(settled.P,carrier,support);
                view.R=RotateMountYaw(settled.R,turn);
                view.F=RotateMountYaw(settled.F,turn);
            }
            releaseMs=0;covering=false;
            exiting=transition==MountTransfer::Exit || now<exitEdge;
            shown=view;held=true;
            return true;
        }
        if(held) {
            held=false;
            releaseOffset=Subtract(shown.P,view.P);
            const float cross=view.F.x*shown.F.y-view.F.y*shown.F.x;
            const float dot=view.F.x*shown.F.x+view.F.y*shown.F.y;
            releaseYaw=std::atan2(cross,dot);
            const bool nearby=DotProduct(releaseOffset,releaseOffset)<=.50f*.50f && std::fabs(releaseYaw)<=.35f;
            if(nearby) {
                releaseAt=now;
                releaseMs=mounted ? 90 : 150;
            } else if(exiting && !mounted) {
                // Native dismounts can step well off the carrier and face
                // the opposite direction. Conceal the cut and let the game
                // supply the landing pose.
                covering=true;coverAt=now;cutAt=-1;
            }
        }
        if(covering) {
            constexpr double fadeOutMs=55,darkMs=20,fadeInMs=105;
            const double elapsed=now-coverAt;
            if(elapsed<fadeOutMs) {
                cover=float(elapsed/fadeOutMs);
                view=shown;
                return true;
            }
            if(cutAt<0)cutAt=now;
            cover=1.f-std::clamp(float((now-cutAt-darkMs)/fadeInMs),0.f,1.f);
            covering=cover>0;
        }
        if(releaseMs>0) {
            const float elapsed=float((now-releaseAt)/releaseMs);
            if(elapsed>=1) releaseMs=0;
            else {
                const float remainder=1-elapsed*elapsed*(3-2*elapsed);
                view.P=Add(view.P,Scale(releaseOffset,remainder));
                view.F=RotateMountYaw(view.F,releaseYaw*remainder);
                view.R=RotateMountYaw(view.R,releaseYaw*remainder);
            }
        }
        settled=view;carrier=support;have=true;
        return false;
    }
};

// The tracked head displacement is composed later. Remember the native
// character's standing eye height so entering from a crouch or the driver
// seat cannot lower the rail gunner. A cold load uses the retail standing rig.
struct GunnerEyeHeight {
    uintptr_t pawn=0;
    float standing=1.67f;
    void Observe(uintptr_t current,bool onFoot,float eyeAboveFeet) {
        if(pawn!=current) {pawn=current;standing=1.67f;}
        if(current && onFoot && eyeAboveFeet>1.45f && eyeAboveFeet<1.95f) standing=eyeAboveFeet;
    }
};
// Remember the effective on-foot camera datum. Tracked height is applied
// after the mount handoff, so ducking and standing remain physical movements.
class PivotEntryEye {
    BodyOwner owner{};
    std::uintptr_t pawn=0;
    double at=0;
    float height=0;
public:
    void Observe(BodyOwner current,std::uintptr_t currentPawn,double now,float z) {
        if(!current.skeleton || !current.graphics || !currentPawn || !std::isfinite(now) || !std::isfinite(z))return;
        owner=current;pawn=currentPawn;at=now;height=z;
    }
    const float* Height(BodyOwner current,std::uintptr_t currentPawn,double now) const {
        return pawn && pawn==currentPawn && owner.Matches(current.skeleton,current.graphics)
            && now>=at && now-at<=1500 ? &height : nullptr;
    }
};
class MountedSeatView {
    MountSupport first{};
    GameBasis entry{},last{};
    bool active=false,pivotEye=false;
public:
    bool Update(GameBasis& view,const MountSupport& support,bool mounted,bool paused,float standingEye=1.67f,
                const float* pivotEntryZ=nullptr) {
        const bool newMount=active && support.pawn && first.pawn &&
            (support.pawn!=first.pawn || support.generation!=first.generation);
        if(!mounted) {
            if(paused && active && !newMount) {view=last;return true;}
            *this={};return false;
        }
        MountSupport next=support;
        if(!next.pawn || !std::isfinite(next.position.x) || !std::isfinite(next.position.y)
            || !std::isfinite(next.position.z) || !std::isfinite(next.yaw)) next.id=0;
        if(!next.pawn) {next.pawn=first.pawn;next.generation=first.generation;}
        if(!active || newMount || first.id!=next.id) {
            const auto& origin=active && !newMount ? last : view;
            if(!std::isfinite(origin.P.x) || !std::isfinite(origin.P.y) || !std::isfinite(origin.P.z)
                || !std::isfinite(origin.F.x) || !std::isfinite(origin.F.y)
                || !std::isfinite(origin.R.x) || !std::isfinite(origin.R.y)) {
                *this={};return false;
            }
            entry=origin;
            if(!active || newMount) {
                pivotEye=!next.rail && pivotEntryZ && std::isfinite(*pivotEntryZ);
                if(pivotEye) entry.P.z=*pivotEntryZ;
            }
            first=next;active=true;
        } else if(!first.pawn && next.pawn) {
            first.pawn=next.pawn;first.generation=next.generation;
        }
        // The operator circles the pivot as the gun traverses. Only a carrier
        // with an independent transform can move this reference. Tracked head
        // translation and rotation are applied separately to each eye.
        view=entry;
        if(next.id) {
            const float angle=next.yaw-first.yaw;
            view.P=MountCarrierPoint(entry.P,first,next);
            view.F=RotateMountYaw(entry.F,angle);view.R=RotateMountYaw(entry.R,angle);
        }
        if(next.id && next.rail && std::isfinite(next.gunnerFloorZ) && std::isfinite(standingEye))
            view.P.z=next.gunnerFloorZ+standingEye;
        last=view;return true;
    }
    bool UsesPivotEye() const {return active && pivotEye;}
};
// A small physical lean is useful on a mount. Compress further travel so the
// eyes stay at the gunner station and preserve the effective origin at exit.
class MountedHeadTravel {
    Vec3 center{};
    std::uint64_t epoch=0;
    bool active=false;
public:
    bool Update(ReferenceFrame& reference,Vec3 head,std::uint64_t nextEpoch,bool mounted,bool paused) {
        if(epoch!=nextEpoch) {*this={};epoch=nextEpoch;}
        if(!std::isfinite(head.x) || !std::isfinite(head.z)) return false;
        if(!active) {
            if(!mounted) return false;
            center=head;active=true;
        }
        const float x=head.x-center.x,z=head.z-center.z;
        const float radius=std::hypot(x,z);
        constexpr float freeLean=.10f,extraLean=.11f;
        if(radius>freeLean) {
            const float excess=radius-freeLean;
            const float distance=freeLean+extraLean*(excess/(extraLean+excess));
            const float removed=1.f-distance/radius;
            reference.origin.x+=x*removed;
            reference.origin.z+=z*removed;
        }
        const bool ended=!mounted && !paused;
        if(ended) active=false;
        return ended;
    }
};
// A mounted gun's native camera rises/falls with its barrel. Keep the VR eye
// height chosen on entry relative to the native character root instead.
// The render camera is not an identity key: recoil changes it independently.
// Only presentation Z changes: yaw/traverse, vehicle translation, tracked head
// movement, the native camera and ballistic origin retain their own authority.
class MountedViewHeight {
    std::uintptr_t skeleton=0,graphics=0,pawn=0;
    float height=0,rootZ=0;
    double last=0;
    bool have=false,usingPawnRoot=false;
public:
    bool Update(GameBasis& view,const BodyPose& body,double now,bool mounted,
                bool paused,std::uintptr_t owner,const float* pawnZ=nullptr) {
        if(!mounted && !paused) { *this={};return false; }
        if(!std::isfinite(now) || (have && (now<last || now-last>1000))) *this={};
        // Pausing may stop native hierarchy publication entirely. Retain the
        // established mount without sampling a stale or unrelated body.
        if(paused && !mounted && have && (!owner || owner==pawn) && std::isfinite(view.P.z)) {
            last=now;view.P.z=rootZ+height;return true;
        }
        const bool hasPawnRoot=pawnZ && std::isfinite(*pawnZ);
        const float z=hasPawnRoot ? *pawnZ : body.root[14];
        if((have && usingPawnRoot && !hasPawnRoot) || !body.valid || !body.skeleton || !body.graphics
            || !std::isfinite(now) || !std::isfinite(body.timeMs)
            || now<body.timeMs || now-body.timeMs>250
            || !std::isfinite(z) || !std::isfinite(view.P.z)) {
            // A short publication gap must not flicker to the recoiling native
            // camera. Do not refresh last here: truly stale data still expires.
            if(have && (!owner || owner==pawn) && std::isfinite(now) && now>=last
                && now-last<=250 && std::isfinite(view.P.z)) {
                view.P.z=rootZ+height;return true;
            }
            return false;
        }
        const bool same=have && skeleton==body.skeleton && graphics==body.graphics && (!owner || !pawn || pawn==owner)
            && usingPawnRoot==hasPawnRoot && std::fabs(z-rootZ)<2;
        if(!same) {
            *this={};
            if(!mounted) return false;
            const float offset=view.P.z-z;
            if(!std::isfinite(offset) || std::fabs(offset)>3) return false;
            skeleton=body.skeleton;graphics=body.graphics;pawn=owner;usingPawnRoot=hasPawnRoot;height=offset;have=true;
        }
        last=now;rootZ=z;view.P.z=rootZ+height;return true;
    }
};
}
