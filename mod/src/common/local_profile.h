#pragma once
#include <cstdint>
#include <cstddef>
#include <cstring>

namespace fc2vr::native_profile {
#include "../localmap.inc"
// The mapped engine interfaces identify a profile. Unknown has no native offsets.
enum class Build { Unknown, Steam, GOG };
inline uint32_t Rva(Build build, uint32_t gog) {
    if(build==Build::Unknown) return 0;
    size_t lo=0,hi=sizeof(kLocalMap)/sizeof(kLocalMap[0]);
    while(lo<hi) {
        const size_t mid=lo+(hi-lo)/2;
        if(kLocalMap[mid][0]<gog) lo=mid+1; else hi=mid;
    }
    if(lo==sizeof(kLocalMap)/sizeof(kLocalMap[0]) || kLocalMap[lo][0]!=gog) return 0;
    return build==Build::GOG ? gog : kLocalMap[lo][1];
}
// Validate the caller's original guard before selecting its Steam equivalent.
// Relocations are explicit HIGHLOW operands verified in both PE images.
inline bool Expected(Build build,uint32_t base,uint32_t gog,const uint8_t* original,
                     size_t count,uint8_t* out) {
    if(!original || !out || !count || !Rva(build,gog)) return false;
    for(const auto& guard:kLocalGuards) {
        if(guard.rva!=gog || count>guard.size) continue;
        if(std::memcmp(original,guard.gog,count)) return false;
        std::memcpy(out,build==Build::GOG ? guard.gog : guard.steam,count);
        for(const unsigned char* p=(const unsigned char*)guard.relocations;*p;++p) {
            const size_t offset=*p-1;
            if(offset>=count) continue;
            if(offset+4>count) return false; // No partial relocation operands.
            uint32_t value;std::memcpy(&value,out+offset,4);
            value+=base-0x10000000u;std::memcpy(out+offset,&value,4);
        }
        return true;
    }
    return false;
}
}
