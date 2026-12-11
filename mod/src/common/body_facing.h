#pragma once
#include "pose_frame.h"
namespace fc2vr::tracking {
// Dunia uses Z up. Right follows the actual head yaw even when facing backward.
inline bool HeadFacing(Vec3 forward,Vec3& f,Vec3& right) {
    const float n=std::sqrt(forward.x*forward.x+forward.y*forward.y);
    if (!std::isfinite(n) || n<.2f) return false;
    f={forward.x/n,forward.y/n,0}; right={f.y,-f.x,0}; return true;
}
inline bool HeadFacing(Vec3 forward,Vec3 up,Vec3& f,Vec3& right) {
    if(HeadFacing(forward,f,right)) return true;
    // A vertical look has no horizontal forward vector. Its right axis still
    // follows physical turning and gives an upright heading for the torso.
    const float rx=forward.y*up.z-forward.z*up.y;
    const float ry=forward.z*up.x-forward.x*up.z;
    return HeadFacing({-ry,rx,0},f,right);
}
inline float BodyYawDelta(Vec3 body,Vec3 head) {
    return std::atan2(body.x*head.y-body.y*head.x,body.x*head.x+body.y*head.y);
}
} // namespace fc2vr::tracking
