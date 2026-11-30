#pragma once
#include "native_pistol_pose.h"

namespace fc2vr::throwing {
// Native model metres. The bottle is 46 cm including the rag; display it at
// 75% while borrowed. Native launch restores unit scale before physics use.
inline float DisplayScale(int kind) { return kind==2 ? .75f : 1.f; }
inline presentation::Matrix HeldOffset(int kind,int hand) {
    auto m=presentation::Identity();const float s=DisplayScale(kind);
    // Wrist X runs toward the knuckles, Y toward the palm, Z toward the right
    // thumb. Turn the left object's longitudinal axis toward its thumb too;
    // this is a proper rotation, never an inside-out reflected mesh.
    m[0]=m[10]=hand?s:-s;m[5]=s;
    m[12]=.070f;m[13]=.035f;
    // Grenade body is centred on its origin. Bottle origin is its base;
    // seat the lower body (15 cm above the base) between palm and fingers.
    m[14]=kind==2 ? (hand?-1.f:1.f)*.15f*s : 0;
    return m;
}
inline bool UnitLaunchPose(presentation::Matrix& world,int kind) {
    if(presentation::detail::Rigid(world))return true;
    auto m=world;const float s=DisplayScale(kind);
    for(int r=0;r<3;++r)for(int c=0;c<3;++c)m[r*4+c]/=s;
    if(!presentation::detail::Rigid(m))return false;
    world=m;return true;
}
} // namespace fc2vr::throwing
