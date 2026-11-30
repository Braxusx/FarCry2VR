#pragma once
#include "late_pose.h"

namespace fc2vr::presentation {
using FingerPose=std::array<Matrix,15>;
// Learn one settled native free-hand shape for this rig. A weapon switch must
// not replace it with a draw/reload grip. Held items bypass this presentation
// cache; no local animation matrices or gameplay state are changed.
template<unsigned Count> class SettledPose {
    std::uintptr_t owner=0;
    using Pose=std::array<Matrix,Count>;
    Pose first{},held{};
    double since=0,last=0;
    bool observing=false,have=false;
public:
    bool Update(std::uintptr_t rig,double now,bool capture,const Pose& sample,Pose& out) {
        if(owner!=rig || !rig || !std::isfinite(now) || now<last) { *this={};owner=rig; }
        if(!rig || !std::isfinite(now)) return false;
        if(have) { last=now;out=held;return true; }
        if(!capture) { observing=false;last=now;return false; }
        for(const auto& m:sample) if(!detail::Affine(m)) { observing=false;last=now;return false; }
        bool same=observing && now-last<.25;
        for(unsigned f=0;f<Count && same;++f) for(unsigned k=0;k<16;++k)
            if(std::fabs(sample[f][k]-first[f][k])>(k>=12?.001f:.005f)) { same=false;break; }
        if(!same) { first=sample;since=now;observing=true; }
        last=now;
        if(now-since<.3) return false;
        held=sample;have=true;out=held;return true;
    }
};
using FreeFingers=SettledPose<15>;

// The free hand has no object to grasp while the opposite hand holds the monocular.
// Preserve each native knuckle, joint length and bone roll. Give the four fingers
// a shallow resting curl even when the only available sample came from holding a map.
inline bool RelaxMonocularFingers(const FingerPose& source,FingerPose& out) {
    using namespace fc2vr::tracking;
    const auto position=[](const Matrix& m)->Vec3{return {m[12],m[13],m[14]};};
    const auto cross=[](Vec3 a,Vec3 b)->Vec3{return {a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x};};
    const auto unit=[](Vec3 v)->Vec3 {
        const float length=std::sqrt(DotProduct(v,v));
        return length>1e-6f?Scale(v,1.f/length):Vec3{};
    };
    for(const auto& joint:source) if(!detail::Rigid(joint)) return false;
    const Vec3 index=position(source[0]),pinky=position(source[9]);
    const Vec3 forward=unit(Add(index,pinky)),side=unit(Subtract(index,pinky));
    Vec3 palm=unit(cross(side,forward));
    if(DotProduct(palm,palm)<.9f) return false;
    // The projecting thumb pad identifies the palm side on this left-hand rig.
    if(DotProduct(Subtract(position(source[12]),index),palm)<0) palm=Scale(palm,-1.f);
    FingerPose result=source;
    for(unsigned finger=0;finger<4;++finger) {
        const unsigned root=finger*3;
        const Vec3 spread=unit(Add(forward,Scale(side,.09f-.06f*finger)));
        Vec3 anchor=position(source[root]);
        Vec3 lastAxis{};float lastCos=1;
        for(unsigned j=0;j<3;++j) {
            auto& bone=result[root+j];
            Vec3 axis=lastAxis;float cosine=lastCos;
            Vec3 to{};float length=0;
            if(j<2) {
                const Vec3 segment=Subtract(position(source[root+j+1]),position(source[root+j]));
                length=std::sqrt(DotProduct(segment,segment));
                if(length<.005f || length>.08f) return false;
                const Vec3 from=Scale(segment,1.f/length);
                to=unit(Add(spread,Scale(palm,.14f+.30f*j+.045f*finger)));
                axis=cross(from,to);cosine=DotProduct(from,to);
                if(cosine<-.999f) return false;
                lastAxis=axis;lastCos=cosine;
            }
            for(unsigned row=0;row<3;++row) {
                const Vec3 v{bone[4*row],bone[4*row+1],bone[4*row+2]};
                const Vec3 turn=cross(axis,v);
                const Vec3 r=Add(Add(v,turn),Scale(cross(axis,turn),1.f/(1.f+cosine)));
                bone[4*row]=r.x;bone[4*row+1]=r.y;bone[4*row+2]=r.z;
            }
            bone[12]=anchor.x;bone[13]=anchor.y;bone[14]=anchor.z;
            if(j<2) anchor=Add(anchor,Scale(to,length));
        }
    }
    out=result;
    return true;
}
}
