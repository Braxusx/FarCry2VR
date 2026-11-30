#pragma once
#include <cstdint>
#include <cstring>

namespace fc2vr::material_bits {
constexpr unsigned kBodySize=539;
constexpr uint32_t kGogRva=0x40de50, kSteamRva=0x41bce0;
constexpr uint64_t kGogHash=0x7246bf5dcf005994ULL, kSteamHash=0x32b8ebeade3a31a2ULL;
struct Region { unsigned begin, success, failure; };
constexpr Region kRegions[]={{0xbb,0xd5,0xdc},{0xeb,0x105,0x10c},{0x11b,0x134,0x14a}};

inline uint64_t Hash(const uint8_t* data,unsigned size) {
    uint64_t value=14695981039346656037ULL;
    for(unsigned i=0;i<size;++i)value=(value^data[i])*1099511628211ULL;
    return value;
}

// The original routine forms (1ull << index), calls _allshl, then intersects
// two captured dirty-mask words. Test the selected word directly instead.
// Preserve the unsigned-byte index >= 64 rejection: x86 BT alone wraps it.
// Stack offsets here are those of the original routine, not a hook's frame.
// No call/stack changes, floating point, callback, or resource writes are added.
inline bool Patch(const uint8_t* original,uint8_t* result,bool steam) {
    if(Hash(original,kBodySize)!=(steam?kSteamHash:kGogHash))return false;
    std::memcpy(result,original,kBodySize);
    for(const auto& r:kRegions) {
        const uint8_t code[]={
            0x0f,0xb6,0x4e,0x08,       // movzx ecx,byte ptr [esi+8]
            0x80,0xf9,0x40,            // cmp cl,64
            0x73,0,                   // jae native skip
            0x8b,0xd1,                // mov edx,ecx
            0xc1,0xea,0x05,           // shr edx,5 (select low/high word)
            0x8b,0x44,0x94,0x18,      // mov eax,[esp+edx*4+0x18]
            0x0f,0xa3,0xc8,           // bt eax,ecx (index modulo 32)
            0x73,0,                   // jnc native skip
            0xeb,0                    // jmp native update
        };
        uint8_t* p=result+r.begin;
        std::memset(p,0x90,r.success-r.begin);
        std::memcpy(p,code,sizeof code);
        p[8]=static_cast<uint8_t>(r.failure-r.begin-9);
        p[22]=static_cast<uint8_t>(r.failure-r.begin-23);
        p[24]=static_cast<uint8_t>(r.success-r.begin-25);
    }
    return true;
}
}
