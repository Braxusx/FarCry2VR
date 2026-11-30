#pragma once
#include <cstdint>
#include <cstddef>
namespace fc2vr::weapons {
// Exact native IsJammed accessor on verified Steam/GOG images:
// mov eax,[ecx+24h]; xor ecx,ecx; cmp [eax+18h],ecx; setg cl; mov al,cl; ret.
inline constexpr unsigned char JamAccessor[] = {0x8B,0x41,0x24,0x33,0xC9,0x39,0x48,0x18,0x0F,0x9F,0xC1,0x8A,0xC1,0xC3};
template<class Reader> bool ReadJamState(std::uintptr_t weapon,Reader read,bool& jammed) {
    std::uint32_t controller=0;std::int32_t counter=0;
    const bool known=weapon && weapon<=UINTPTR_MAX-0x28 && read(weapon+0x24,&controller,sizeof controller)
        && controller && controller<=UINT32_MAX-0x1C
        && read(std::uintptr_t(controller)+0x18,&counter,sizeof counter);
    jammed=known && counter>0;return known;
}
template<class Reader> bool ReadJammed(std::uintptr_t weapon,Reader read) {
    bool jammed=false;return ReadJamState(weapon,read,jammed) && jammed;
}
}
