#pragma once
#include <cstdint>
#include <cstring>

namespace fc2vr::render_visibility {
struct WorldPasses {
    bool binocular;
    bool normalOnFoot;
    bool localMap;
};

constexpr WorldPasses PrimaryWorldPasses(bool primaryStereo,int vehicleMode,bool riding,
                                         bool normalControls,bool localMapView,bool mounted,bool quadTransition=false) {
    if (!primaryStereo) return {};
    const bool onFoot = vehicleMode == 0 && !riding;
    const bool normal = onFoot && normalControls;
    const bool map = onFoot && localMapView;
    // Both driving and map_driving use mode 1. The cockpit world uses the
    // tracked eyes even when the ride camera is smoothing a moving vehicle.
    const bool driver = vehicleMode == 1;
    // Entering/leaving the ATV temporarily takes away the driving controls.
    // Both world eyes are still tracked. Keep their common occlusion test
    // without granting on-foot visibility reuse to the animation.
    const bool quad = vehicleMode==0 && quadTransition;
    return {!mounted && (normal || map || driver || quad), normal, map};
}

struct Layout {
    uintptr_t configVtable;
    uintptr_t antiPortalVtable;
};
constexpr Layout Gog{0xdbde6c,0xdbdca8};
constexpr Layout Steam{0xe460e0,0xe45f1c};

inline bool Matches(const uint8_t* config,uintptr_t imageBase,Layout layout) {
    if (!config || !imageBase) return false;
    uintptr_t type=0;
    std::memcpy(&type,config,sizeof type);
    if (type!=imageBase+layout.configVtable) return false;
    std::memcpy(&type,config+0x3d8,sizeof type);
    return type==imageBase+layout.antiPortalVtable;
}

// The native renderer copy constructor and subsequent preset refresh both
// copy these fields as DWORDs. Do not write any neighboring config field.
inline void Apply(uint8_t* config,uint32_t antiPortalsDisabled,uint32_t visibilityTestDisabled) {
    if (std::memcmp(config+0x70,&antiPortalsDisabled,sizeof antiPortalsDisabled))
        std::memcpy(config+0x70,&antiPortalsDisabled,sizeof antiPortalsDisabled);
    if (std::memcmp(config+0x84,&visibilityTestDisabled,sizeof visibilityTestDisabled))
        std::memcpy(config+0x84,&visibilityTestDisabled,sizeof visibilityTestDisabled);
}
}
