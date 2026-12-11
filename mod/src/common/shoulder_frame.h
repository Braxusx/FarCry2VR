#pragma once
#include "pose_frame.h"
#include <algorithm>
#include <cmath>

namespace fc2vr::shoulder {
inline bool Finite(tracking::Vec3 v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}
inline bool Unit(tracking::Vec3 v) {
    return Finite(v) && std::fabs(tracking::DotProduct(v,v)-1.f)<.02f;
}
// Shared anatomical estimate in the pose's coordinate space. Keeping this
// estimate common prevents shoulder anchoring and room movement disagreeing.
inline bool NeckOffset(tracking::Vec3 forward,tracking::Vec3 up,float scale,tracking::Vec3& out) {
    if(!Unit(forward) || !Unit(up) || std::fabs(tracking::DotProduct(forward,up))>.02f
        || !std::isfinite(scale) || scale<=0)return false;
    out=tracking::Scale(tracking::Add(forward,up),-.08f*scale);return Finite(out);
}
// Estimate the neck 8 cm below and behind the eyes (the F.E.A.R./SoF model),
// then reconstruct an upright eye anchor on the torso heading. Configured
// shoulder offsets keep their neutral fit. Head rotation about a fixed neck
// cannot crouch the shoulders; real translation passes through immediately.
// Reference space is +Y up / -Z forward, with positions already world-scaled.
// This is presentation only: never feed the result back to tracking or stance.
inline bool Anchor(tracking::Vec3 eyes,tracking::Vec3 headForward,tracking::Vec3 headUp,
                   tracking::Vec3 torsoForward,float scale,tracking::Vec3& out) {
    if(!Finite(eyes) || !Unit(headForward) || !Unit(headUp) || !Unit(torsoForward)
        || std::fabs(tracking::DotProduct(headForward,headUp))>.02f
        || std::fabs(torsoForward.y)>.001f || !std::isfinite(scale) || scale<=0) return false;
    tracking::Vec3 offset;if(!NeckOffset(headForward,headUp,scale,offset))return false;
    const auto neck=tracking::Add(eyes,offset);
    const auto anchor=tracking::Add(neck,tracking::Scale(tracking::Add(torsoForward,{0,1,0}),.08f*scale));
    if(!Finite(anchor)) return false;
    out=anchor;return true;
}
// Give the eyes room above the native collar during steep downward looks.
// Only the neck skin uses this shift. The tracked eyes and physics stay put.
inline float CollarDrop(float headUp,float clearance,float scale) {
    if(!std::isfinite(clearance) || !std::isfinite(headUp) || !std::isfinite(scale) || scale<=0) return 0;
    const float look=std::clamp((-headUp-.45f)/.35f,0.f,1.f);
    return look*std::clamp(.085f*scale-clearance,0.f,.16f*scale);
}
inline bool Basis(float* forward,const float* up,float* right) {
    float dot=0;for(int i=0;i<3;++i)dot+=forward[i]*up[i];
    float length=0;for(int i=0;i<3;++i){forward[i]-=up[i]*dot;length+=forward[i]*forward[i];}
    if(!std::isfinite(length) || length<0.0001f)return false;
    length=std::sqrt(length);for(int i=0;i<3;++i)forward[i]/=length;
    right[0]=forward[1]*up[2]-forward[2]*up[1];
    right[1]=forward[2]*up[0]-forward[0]*up[2];
    right[2]=forward[0]*up[1]-forward[1]*up[0];
    length=0;for(int i=0;i<3;++i)length+=right[i]*right[i];
    if(!std::isfinite(length) || length<0.0001f)return false;
    length=std::sqrt(length);for(int i=0;i<3;++i)right[i]/=length;
    // The cross product defines anatomical right through a full turn. A body-
    // hemisphere sign correction would exchange shoulders beyond +/-90 deg.
    return true;
}
}
