#pragma once
#include <cmath>
#include <cstdint>

namespace fc2vr::depth {
// One native target supplies both eye guides and held-item occlusion. Most
// scenes identify metres on the first sample. A blank target or a close-up
// below one metre is ambiguous, so retry later without stalling every frame.
class LinearDepthUnits {
    enum class Units { Unknown, Metres, Normalized };
    Units units = Units::Unknown;
    unsigned attempts = 0;
    std::uint64_t nextProbe = 0;
public:
    bool Known() const { return units != Units::Unknown; }

    template<class Probe>
    float Scale(float farPlane, std::uint64_t now, Probe maximum) {
        if (units == Units::Unknown && attempts < 8 && now >= nextProbe) {
            ++attempts;
            nextProbe = now + 1500;
            const float high = maximum();
            if (std::isfinite(high)) {
                if (high > 1.001f) units = Units::Metres;
                else if (high >= .999f) units = Units::Normalized;
            }
        }
        return units == Units::Metres ? 1.f : farPlane;
    }
};
}
