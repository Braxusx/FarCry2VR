#pragma once
#include "scope_stabilization.h"
namespace fc2vr::virtual_gunstock {
using namespace presentation;
using tracking::Vec3;
inline bool Sniper(uint32_t key){return key==0x3f2a9792u || key==0xd3f3fb35u || key==0xdee682f4u;}
// Smooth the supported weapon in tracking space, so walking/turning the
// player does not leave the gun trailing behind the body in world space.
class Filter {
    physical_scope::StabilizationOwner owner{};
    Matrix shown=Identity();
    uint64_t sample=0;double last=0;bool have=false;
public:
    void Clear(){*this={};}
    bool Update(const physical_scope::StabilizationOwner& next,uint64_t sequence,double now,
                float scale,const Matrix& target,Matrix& output) {
        if(!next.weapon || !next.twoHand || !sequence || !std::isfinite(now)
            || !std::isfinite(scale)||scale<=0 || !detail::Rigid(target)) {
            Clear();output=target;return false;
        }
        if(!have || !(owner==next) || sequence<sample || now<last || now-last>.1) {
            shown=target;owner=next;have=true;
        } else if(sequence==sample){output=shown;return true;}
        else {
            const float angle=physical_scope::RotationAngle(shown,target);
            const float normalized=angle/.104719755f; // six-degree deliberate turn knee
            const float tau=.18f/(1+normalized*normalized*normalized*normalized);
            const float alpha=angle>.13962634f?1.f:float(1-std::exp(-(now-last)/tau));
            auto smooth=hold_detail::Blend(shown,target,alpha);
            const float lag=physical_scope::RotationAngle(smooth,target);
            if(lag>.06981317f)smooth=hold_detail::Blend(target,smooth,.06981317f/lag);
            float distance=0;
            for(unsigned j=12;j<15;++j){const float d=target[j]-shown[j];distance+=d*d;}
            distance=std::sqrt(distance);
            const float pTau=.12f/(1+(distance/(.08f*scale))*(distance/(.08f*scale)));
            const float pAlpha=distance>.20f*scale?1.f:float(1-std::exp(-(now-last)/pTau));
            float remaining=0;
            for(unsigned j=12;j<15;++j){smooth[j]=shown[j]+(target[j]-shown[j])*pAlpha;const float d=smooth[j]-target[j];remaining+=d*d;}
            remaining=std::sqrt(remaining);
            if(remaining>.04f*scale)for(unsigned j=12;j<15;++j)smooth[j]=target[j]+(smooth[j]-target[j])*(.04f*scale/remaining);
            shown=smooth;
        }
        sample=sequence;last=now;output=shown;return detail::Rigid(output);
    }
};
}
