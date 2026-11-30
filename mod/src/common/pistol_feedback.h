#pragma once
#include "native_pistol_pose.h"
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace fc2vr::pistol {
enum class Cue { Insert, Pull, Release };
// The native CLIP pivot is near the floorplate. Wrist X points toward the
// knuckles, Y into the closed palm, and -Z toward the left thumb. Seat the
// lower magazine body inside that palm, with its feed end toward the thumb.
inline presentation::Matrix MagazineGrip() {
    auto m=presentation::Identity();m[0]=m[10]=-1;
    m[12]=.070f;m[13]=.030f;m[14]=.045f;
    return m;
}
// Only our short, canonical locally decoded PCM cues are accepted. Missing or
// malformed private audio stays silent; never substitute a Windows alert.
inline bool ValidCueWave(const void* data,std::size_t size) {
    if(!data || size<46 || size>65536)return false;
    const auto* p=static_cast<const std::uint8_t*>(data);
    auto u16=[&](unsigned i){return unsigned(p[i])|(unsigned(p[i+1])<<8);};
    auto u32=[&](unsigned i){return std::uint32_t(u16(i))|(std::uint32_t(u16(i+2))<<16);};
    return !std::memcmp(p,"RIFF",4) && u32(4)==size-8 && !std::memcmp(p+8,"WAVEfmt ",8)
        && u32(16)==16 && u16(20)==1 && u16(22)==1 && u32(24)==32000
        && u32(28)==64000 && u16(32)==2 && u16(34)==16
        && !std::memcmp(p+36,"data",4) && u32(40)==size-44 && !(u32(40)&1);
}
}
