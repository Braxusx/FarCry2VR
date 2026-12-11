#pragma once
#include <atomic>

namespace fc2vr::handedness {
// The XR producer changes this mapping at a neutral input boundary. Existing
// fixed device identities (profiles, palm offsets, bindings) stay physical.
inline std::atomic<bool> useLeft{false};
inline bool LeftHanded() { return useLeft.load(std::memory_order_relaxed); }
constexpr int SideForRole(int role,bool leftHanded) { return role ^ int(leftHanded); }
inline int PhysicalSide(int role) { return SideForRole(role,LeftHanded()); }

template<class Hand> inline Hand ForRole(const Hand (&physical)[2],int role,bool leftHanded) {
    auto sample=physical[SideForRole(role,leftHanded)];
    const auto& layout=physical[role];
    // Preserve custom named bindings and the platform menu button. Trigger,
    // squeeze, palm fit and tracking evidence follow the anatomical controller.
    sample.stick=layout.stick;
    sample.stickClick=layout.stickClick;
    sample.btn1=layout.btn1;
    sample.btn2=layout.btn2;
    sample.menu=layout.menu;
    return sample;
}
}
