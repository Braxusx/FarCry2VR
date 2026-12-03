#pragma once
#include <cstdint>

namespace fc2vr::accuracy {
// Offsets of Dunia's authored profiles inside the current weapon's tuning.
// The selector returns other profiles for jumping and for native ADS.
inline uintptr_t SupportedProfile(uintptr_t tuning, uintptr_t selected) {
    if (!tuning) return selected;
    if (selected == tuning + 0x234) return tuning + 0x30c; // Standing
    if (selected == tuning + 0x2a0) return tuning + 0x378; // Crouching
    return selected;
}
}
