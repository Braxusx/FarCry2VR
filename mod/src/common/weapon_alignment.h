#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace fc2vr::alignment {
struct Weapon {
    uintptr_t owner = 0;
    uint32_t key = 0;
    std::array<float,3> origin{};
    std::array<float,4> degrees{};
    bool Same(const Weapon& other) const {
        return owner && key && owner == other.owner && key == other.key;
    }
};
using Sliders = std::array<int,4>;
inline Sliders Display(const Weapon& weapon) {
    Sliders values{};
    for(size_t i=0; i<values.size(); ++i) values[i]=int(std::lround(weapon.degrees[i]*10.f));
    return values;
}
// Dunia converts slider positions through a float fraction. Some negative
// values read back one tick away immediately after seeding the widget.
inline Sliders Edits(const Weapon& opened, const Sliders& seeded, const Sliders& shown) {
    auto values=Display(opened);
    for(size_t i=0;i<values.size();++i)
        values[i]=std::clamp(values[i]+shown[i]-seeded[i],-100,100);
    return values;
}
// Preserve the original precision of every axis the player did not edit.
inline bool Apply(const Weapon& opened, const Sliders& values, Weapon& current) {
    if(!opened.Same(current)) return false;
    const auto original=Display(opened);
    for(int v:values) if(v < -100 || v > 100) return false;
    for(size_t i=0; i<values.size(); ++i)
        if(values[i]!=original[i]) current.degrees[i]=values[i]*.1f;
    return true;
}
}
