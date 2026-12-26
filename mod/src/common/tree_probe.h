#pragma once
#include <cstdint>
#include <cmath>
namespace fc2vr::treeprobe {
// GOG 104634B0 evaluates local point = origin + t * axis.
// The byte at 44 is tested by both 1045BE3C and 1045E866.
struct Branch {
    float origin[3];
    uint8_t unknown[0x38-12];
    float axis[3];
    uint8_t skip,pad[3];
    bool Valid() const {
        for(unsigned i=0;i<3;++i)
            if(!(std::fabs(origin[i])<1000 && std::fabs(axis[i])<1000))return false;
        return true;
    }
};
static_assert(sizeof(Branch)==0x48);
constexpr unsigned Limit=64;
struct Flags {
    uint32_t bits[2]{};
    void Record(unsigned i,const Branch& b){
        if(i<Limit && b.skip)bits[i/32]|=uint32_t(1)<<(i%32);
    }
};
struct Clock {
    uint64_t due=0;
    bool Sample(uint64_t now){
        if(now<due)return false;
        due=now+250;
        return true;
    }
};
}
