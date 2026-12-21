#pragma once
#include "pose_frame.h"
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace fc2vr::tracking {
// The quad dismount uses the cinematic map, then the player capsule keeps
// sliding for ~1.5 s on foot. That motion is not the opening taxi ride.
class QuadView {
    std::uintptr_t seat=0;
    double last=0,change=0,landed=0;
    float lift=0;
    bool exiting=false,animated=false,land=false,cut=false;
    GameBasis previous{};
    Vec3 offset{};
    float yaw=0;

    static float Ease(double ms,double length) {
        const float u=float(std::clamp(ms/length,0.,1.));
        return u*u*(3-2*u);
    }
public:
    // Called before passive ride detection, once per scene. Never infer a
    // dismount from a lost grip, an untracked hand or a change to stick input.
    bool Update(double now,std::uintptr_t quad,int mode,bool cinematic,bool reset) {
        if(reset || !std::isfinite(now) || now<last || now-last>350 || (mode && !quad)) *this={};
        if(reset || !std::isfinite(now)) return false;
        last=now;
        if(quad && mode==1) {
            if(seat!=quad || exiting) {
                *this={};seat=quad;last=change=now;
            }
            lift=.09f*Ease(now-change,180);
            return false;
        }
        if(!seat) return false;
        if(!exiting) {exiting=true;change=now;animated=cinematic;}
        if(!cinematic && !landed) {landed=now;land=animated;}
        if((landed && (cinematic || now-landed>=2000)) || now-change>4000) {
            *this={};return false;
        }
        return true;
    }

    // A blocked exit can skip the clip and relocate the eye in a single
    // frame. Only cover this abrupt cut, never an ordinary animated exit.
    float Cover() const {
        return cut ? 1-Ease(last-change-200,130) : 0;
    }

    void Apply(GameBasis& view) {
        if(!seat) return;
        view.P.z+=lift*(exiting?1-Ease(last-change,300):1);
        if(!exiting || !landed) {previous=view;return;}
        if(!animated) {
            const auto d=Subtract(previous.P,view.P);
            if(last-change<70 && DotProduct(d,d)>.5f*.5f) cut=true;
            return;
        }
        // The final keyed eye and the first gameplay eye can disagree by
        // ~10 cm and 11 degrees. Fade just that discontinuity, preserving
        // subsequent native motion and the unfiltered XR head pose.
        if(land) {
            land=false;
            const auto d=Subtract(previous.P,view.P);
            const float a=std::remainder(std::atan2(previous.F.y,previous.F.x)-
                std::atan2(view.F.y,view.F.x),6.28318531f);
            if(DotProduct(d,d)<.35f*.35f && std::fabs(a)<.52f) {offset=d;yaw=a;}
        }
        if(last-landed>=140) return;
        const float w=1-Ease(last-landed,140);
        view.P=Add(view.P,Scale(offset,w));
        const float c=std::cos(yaw*w),s=std::sin(yaw*w);
        for(auto* v:{&view.R,&view.F,&view.U}) *v={c*v->x-s*v->y,s*v->x+c*v->y,v->z};
    }
};
} // namespace fc2vr::tracking
