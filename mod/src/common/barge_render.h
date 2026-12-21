#pragma once
#include <algorithm>
#include <cmath>

namespace fc2vr::barge_render {
struct Bounds { float h, v; };

// The main and reflected views already have a symmetric border for water.
// On the deck, avoid applying the default 25% culling margin a second time.
// Keep the full render surface plus a jitter guard, and cover the outermost
// visible ray from either eye even at the near plane of a parallel rig.
inline Bounds Cull(Bounds original, Bounds visible, float nearPlane, float halfIpd,
                   float parallel, float forward, float vertical) {
    if (!(nearPlane >= .05f && nearPlane <= 1.f && halfIpd > 0 && halfIpd <= .09f &&
          parallel >= .999999f && std::fabs(forward) < .0005f && std::fabs(vertical) < .0005f &&
          visible.h > 0 && visible.v > 0)) return original;
    const float guard = 1.03f;
    const float h = (std::max)(original.h / 1.25f, visible.h + halfIpd / nearPlane);
    const float v = (std::max)(original.v / 1.25f, visible.v);
    return {(std::min)(original.h, h * guard), (std::min)(original.v, v * guard)};
}
}
