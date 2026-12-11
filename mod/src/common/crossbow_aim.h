#pragma once
#include "pose_frame.h"
namespace fc2vr::crossbow_aim {
using namespace tracking;
inline Vec3 TowardReticle(Vec3 muzzle,Vec3 sight,Vec3 target) {
    const auto delta=Subtract(target,muzzle);
    const float sq=DotProduct(delta,delta),forward=DotProduct(delta,sight);
    if(!std::isfinite(sq)||sq<1e-8f||!std::isfinite(forward)||forward<=.20f)return sight;
    const auto direction=Scale(delta,1/std::sqrt(sq));
    return DotProduct(direction,sight)>=.9f?direction:sight;
}
}
