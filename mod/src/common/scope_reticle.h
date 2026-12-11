#pragma once
#include <array>

namespace fc2vr::physical_scope {
struct ReticlePoint { float x,y; };
// Two centered strokes in optical coordinates. Width is angular and stays
// independent of the eye-to-lens distance when drawn in the scope.
inline constexpr std::array<ReticlePoint,12> Crosshair{{
    {-1,-.007f},{1,-.007f},{1,.007f}, {-1,-.007f},{1,.007f},{-1,.007f},
    {-.007f,-1},{.007f,-1},{.007f,1}, {-.007f,-1},{.007f,1},{-.007f,1}
}};
}
