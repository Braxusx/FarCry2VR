#pragma once
#include <cstdint>

namespace fc2vr::presentation {

struct MapHandContext {
    std::uint64_t spaceGeneration=0, roomEpoch=0;
    std::uintptr_t skeleton=0, graphics=0;
    bool leftHanded=false;

    bool operator==(const MapHandContext& other) const {
        return spaceGeneration==other.spaceGeneration && roomEpoch==other.roomEpoch
            && skeleton==other.skeleton && graphics==other.graphics && leftHanded==other.leftHanded;
    }
};

template<class Pose>
class MapHandPoseHold {
public:
    struct Sample {
        Pose grip{}, aim{};
        bool questTouch=false, runtimePalm=false, fittedPalm=false;
    };

    // The grip and aim must come from the same tracked sample. The cache
    // stores geometry only and deliberately has no input buttons or timeout.
    const Sample* Update(bool map, const MapHandContext& current, bool tracked, const Sample& latest) {
        if (!map || !(current==context)) {
            have=false;
            context=current;
        }
        if (!map) return nullptr;
        if (tracked) {
            saved=latest;
            have=true;
            return nullptr;
        }
        return have ? &saved : nullptr;
    }

private:
    Sample saved{};
    MapHandContext context{};
    bool have=false;
};
}
