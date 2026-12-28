#pragma once
#include <cmath>
#include <cstdint>

namespace fc2vr::radio {
inline float ExteriorGain(float metres) {
    if(!std::isfinite(metres) || metres<0 || metres>=35) return 0;
    if(metres<=3) return 1;
    const float t=(metres-3)/32;
    const float amplitude=1-t*t*(3-2*t);
    return amplitude*amplitude;
}

// Getting in and out, seat changes, field repairs and safehouse doors all use the
// game's cinematic action map for about 1 to 2 seconds. The radio plays on through
// them. From a seat it plays on for as long as the transition lasts; on foot only a
// scene longer than ShortSceneMs (a story scene) still pauses it. Menus and loading
// screens are not transitions and pause it as before.
constexpr uint64_t ShortSceneMs=4000;
struct ExteriorRoute {
    bool fromSeat=false,active=false;
    uint64_t since=0;
    bool Update(bool seat,bool transition,bool source,uint64_t now) {
        if(transition && !active) since=now;
        active=transition;
        if(seat) fromSeat=true;
        else if(!transition) fromSeat=false;
        // The cinematic flag can arrive before the seat map drops.
        return source && (transition ? fromSeat || now-since<ShortSceneMs : !seat);
    }
};
}
