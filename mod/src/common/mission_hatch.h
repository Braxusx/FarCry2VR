#pragma once
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>
#include "dunia_name.h"

namespace fc2vr::mission_hatch {
// A2SM06_BargeSequence's proximity trigger. It moves with the barge.
constexpr std::uint64_t Trigger = 2054386101528822739ull;

// Only the retail A2SM06 graph. Keep the native one-shot trigger and its
// smoke, ferry, objective and encounter callbacks. Jump over the matching
// camera, weapon and invincibility setup/teardown as one unit. The Lua VM
// compiles a private copy. No loose file or permanent archive change.
inline bool ManualGraph(std::string_view source,std::string& copy) {
    constexpr std::string_view link=".Out = self._type.f_101_Out;";
    if(source.size()!=53135 || source.find("2054386101528822739")==source.npos) return false;
    const auto at=source.find(link);
    if(at==source.npos || source.find(link,at+1)!=source.npos ||
       source.find("function export:f_115_Out()")==source.npos) return false;
    if(source.find('\0')!=source.npos) return false;
    std::string verified(source);
    if(dunia::Crc(verified.c_str())!=0xadf4d9a1u) return false;
    copy.swap(verified);
    copy.replace(at+link.find("101"),3,"115");
    return true;
}

// The use point is at the edge of the opening, about 70 cm from the
// visible engine centre. Measure the gaze hit on the deck, so looking
// past the hatch or along the horizon never snaps to the engine.
inline bool OnDeckOpening(const float* eye, const float* forward, const float* pivot) {
    if (!(forward[2] < -0.1f)) return false;
    const float t = (pivot[2] - eye[2]) / forward[2];
    if (!(t > 0.f && t < 3.5f)) return false;
    const float dx = eye[0] - pivot[0] + t * forward[0];
    const float dy = eye[1] - pivot[1] + t * forward[1];
    return dx*dx + dy*dy <= .8f*.8f;
}

inline bool LookAngles(const float* eye, const float* forward, const float* pivot, float* angles) {
    float x = forward[0], y = forward[1], z = forward[2];
    const float norm = x*x + y*y + z*z;
    if (!(norm >= .98f && norm <= 1.02f)) return false;
    for (int i=0; i<3; ++i)
        if (!std::isfinite(eye[i]) || !std::isfinite(pivot[i])) return false;
    if (OnDeckOpening(eye, forward, pivot)) {
        x = pivot[0] - eye[0];
        y = pivot[1] - eye[1];
        z = pivot[2] - eye[2];
    }
    angles[0] = std::atan2(z, std::sqrt(x*x + y*y));
    angles[1] = 0.f;
    angles[2] = std::atan2(-x, y);
    return true;
}
}
