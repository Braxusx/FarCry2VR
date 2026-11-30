#pragma once
#include <cmath>
#include <cstdint>

namespace fc2vr::presentation {
struct CullLens {
    float fov=0, aspect=0;
    bool Valid() const {
        return std::isfinite(fov) && fov>.05f && fov<3.f
            && std::isfinite(aspect) && aspect>.1f && aspect<8.f;
    }
};

// The game keeps its native aim animation active while the monocular is
// lowered. The full stereo world should use the last ordinary map's detail
// projection; the zoomed scope still consumes the game's live camera.
class MonocularCullLens {
    CullLens paperMap;
    std::uint64_t space=0, releasedAt=0;
    bool wasZoomed=false, returning=false;
public:
    CullLens Update(bool map, bool zoomed, std::uint64_t generation, std::uint64_t now,
                    CullLens native, CullLens fallback) {
        if(!map || generation!=space) {
            *this={};
            space=generation;
        }
        if(!map) return native;
        if(zoomed) {
            wasZoomed=true;
            returning=false;
            return paperMap.Valid()?paperMap:(fallback.Valid()?fallback:native);
        }
        if(wasZoomed) {
            wasZoomed=false;
            returning=true;
            releasedAt=now;
        }
        if(returning) {
            const CullLens held=paperMap.Valid()?paperMap:fallback;
            if(held.Valid() && now>=releasedAt && now-releasedAt<600
                && (!native.Valid() || native.fov<held.fov-.015f)) return held;
            returning=false;
        }
        if(native.Valid()) paperMap=native;
        return native;
    }
};
}
