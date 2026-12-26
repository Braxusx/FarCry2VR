#pragma once
#include <cmath>

namespace fc2vr::presentation {
// The bed watch stops updating before the exterior time lapse ends. Keep
// native animation until the camera rejoins the player's camera bone.
struct SafehouseSleep {
    double armedUntil=-1;
    bool detached=false;

    bool Update(double nowMs, bool watch, bool reset, float separationSq) {
        if(reset) { *this={}; return false; }
        if(watch) armedUntil=nowMs+1000;
        if(!std::isfinite(separationSq) || separationSq<0) return detached;
        if(detached) {
            if(separationSq<=0.25f*0.25f) {
                detached=false;
                armedUntil=-1;
            }
        } else if(nowMs<=armedUntil && separationSq>=0.75f*0.75f) {
            detached=true;
        }
        return detached;
    }
};
}
