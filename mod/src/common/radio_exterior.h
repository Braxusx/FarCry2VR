#pragma once
#include <cmath>

namespace fc2vr::radio {
inline float ExteriorGain(float metres) {
    if(!std::isfinite(metres) || metres<0 || metres>=35) return 0;
    if(metres<=3) return 1;
    const float t=(metres-3)/32;
    const float amplitude=1-t*t*(3-2*t);
    return amplitude*amplitude;
}

// Only a transition immediately following a seat may override a cinematic
// pause. A later safehouse door, menu or loading screen still pauses audio.
struct ExteriorRoute {
    bool fromSeat=false;
    bool Update(bool seat,bool transition,bool source) {
        if(seat) fromSeat=true;
        else if(!transition) fromSeat=false;
        // The cinematic flag can arrive before the seat map drops.
        return source && (transition ? fromSeat : !seat);
    }
};
}
