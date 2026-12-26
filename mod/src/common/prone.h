#pragma once
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>

namespace fc2vr::prone {
inline std::atomic<bool> hideBody{false}, enabled{false};
// Only the camera thread publishes a settled, manually crouched pawn.
// Only fresh presses from the input thread can request prone on that pawn.
inline std::atomic<uintptr_t> crouched{0}, request{0};
inline void Observe(uintptr_t pawn) {
    if (!enabled) pawn=0;
    if (crouched.exchange(pawn)!=pawn) request=0;
}
inline bool Active() {
    const auto pawn=request.load();
    return pawn && enabled && pawn==crouched.load();
}
struct Cycle {
    uintptr_t returning=0;
    bool consumed=false;
    // Return true only when the native crouch toggle should receive the input.
    bool Route(bool down,bool pressed,bool walking) {
        const auto pawn=crouched.load();
        if (!enabled || returning!=pawn) returning=0;
        if (!down) {consumed=false;return false;}
        if (pressed) {
            consumed=false;
            if (walking && enabled && pawn) {
                if (Active()) { request=0;returning=pawn;consumed=true; }
                else if (!returning) { request=pawn;consumed=true; }
                // Keep forwarding rise attempts until native clearance permits standing.
            }
        }
        return !consumed;
    }
};
inline constexpr float EyeHeight=.38f;
struct View {
    uintptr_t owner=0;
    double time=0;
    float blend=0;
    float Offset(uintptr_t pawn,bool low,float height,double now) {
        if (!pawn || !std::isfinite(height) || height<.2f || height>2.2f) {
            *this={};return 0;
        }
        if (pawn!=owner || now<time || now-time>350) {owner=pawn;blend=0;time=now;}
        const float step=float(now-time)/240.f;
        time=now;
        blend=std::clamp(blend+(low?step:-step),0.f,1.f);
        return blend*blend*(3-2*blend)*(EyeHeight-height);
    }
};
}
