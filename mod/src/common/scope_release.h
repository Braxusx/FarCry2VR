#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include "pose_frame.h"
#include "pose_authority.h"
#include "support_pose.h"

namespace fc2vr::presentation {
struct ScopeRay {
    Vec3 origin{}, direction{};
};

// Keep the sight in the tracked controller frame measured before native zoom.
// Scoped animation can reparent the model and move the Camera and sight bones.
class ScopeAim {
    const void* weapon=nullptr;
    authority::Stamp sample{};
    SupportHold support{};
    ScopeRay relative{};
public:
    bool Update(const void* owner,const authority::Stamp& stamp,bool aiming,
                const Matrix& right,const Matrix& left,const SupportHold& current,
                const ScopeRay& measured,ScopeRay& posed) {
        using namespace tracking;
        if(weapon!=owner || !authority::SameContext(sample,stamp,1)
            || (support.mode==SupportMode::Rifle && !authority::SameContext(sample,stamp,0))) *this={};
        if(!owner || !stamp.sequence || !stamp.focused || !stamp.synced || !detail::Rigid(right))return false;
        if(aiming && !weapon)return false;
        const auto grip=aiming?support:current;
        auto steered=right;
        if(grip.mode==SupportMode::Rifle) {
            Matrix seated;
            if(!SupportedControllers(right,left,grip,steered,seated))return false;
        }
        const GameBasis basis{{steered[0],steered[1],steered[2]},{steered[4],steered[5],steered[6]},
            {-steered[8],-steered[9],-steered[10]},{steered[12],steered[13],steered[14]}};
        if(!aiming) {
            if(!detail::Finite(measured.origin) || !detail::Finite(measured.direction)
                || DotProduct(measured.direction,measured.direction)<.8f)return false;
            weapon=owner;support=grip;
            relative={basis.ReferencePosition(measured.origin),basis.ReferenceDirection(measured.direction)};
        }
        sample=stamp;
        posed={basis.Position(relative.origin),basis.Direction(relative.direction)};
        return true;
    }
};

class ScopeRelease {
    const void* weapon=nullptr;
    std::uint64_t space=0, started=0;
    bool hadIntent=false, released=false, closing=false;
public:
    void Reset() { *this={}; }
    void Update(const void* owner,std::uint64_t generation,std::uint64_t now,
                bool wasScoped,bool aimIntent,float fovRatio) {
        if(owner!=weapon || generation!=space) {
            Reset();
            weapon=owner;space=generation;
        }
        if(!owner)return;
        if(aimIntent) { released=closing=false; }
        else if(wasScoped && hadIntent) { released=closing=true;started=now; }
        hadIntent=aimIntent;
        if(closing && (now<started || now-started>=360 || fovRatio>=.96f))closing=false;
    }
    bool Closing() const {return closing;}
    bool Released() const {return released;}
    bool PresentFor(const void* owner,float distanceMetres) {
        if(owner!=weapon || !released)return false;
        if(!closing && distanceMetres>=.42f)released=false;
        return released;
    }
};

inline bool ShowTrackedScope(bool lastShown,bool aimIntent,float fovRatio,float entryRatio,
                             const ScopeRelease& release) {
    if(release.Closing())return true;
    return aimIntent && (lastShown || fovRatio<=entryRatio);
}

// The rear of the rifle can extend behind the wrist when the player stays
// leaned into the optic. Ease the rendered hold out of the near-eye region.
inline tracking::Vec3 ScopeEyeClearance(tracking::Vec3 fromEye,tracking::Vec3 forward,float scale) {
    using namespace tracking;
    const float lengthSq=DotProduct(forward,forward);
    const float distanceSq=DotProduct(fromEye,fromEye);
    if(!std::isfinite(scale)||scale<=0 || !std::isfinite(lengthSq)||lengthSq<.5f
        || !std::isfinite(distanceSq) || distanceSq>=.42f*.42f*scale*scale)return {};
    forward=Scale(forward,1/std::sqrt(lengthSq));
    const float depth=DotProduct(fromEye,forward);
    if(depth<-.06f*scale)return {};
    const float side=std::sqrt(std::max(0.f,distanceSq-depth*depth))/scale;
    const float t=std::clamp((.26f-side)/.14f,0.f,1.f);
    const float sideWeight=t*t*(3-2*t);
    const float front=std::clamp((depth/scale+.06f)/.09f,0.f,1.f);
    return Scale(forward,std::clamp(.34f*scale-depth,0.f,.22f*scale)*sideWeight*front*front*(3-2*front));
}
} // namespace fc2vr::presentation
