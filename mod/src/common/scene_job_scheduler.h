#pragma once
#include <cstdint>
#include <cstring>

namespace fc2vr::scene_jobs {
// The constructor reads the general-pool count at this push + direct call.
// Other callers of the getter configure separate engine thread partitions.
struct SchedulerQuery {uint32_t pushRva,nameRva,getterRva;};
constexpr SchedulerQuery Gog{0x2b14af,0xdb3d04,0x2b2370};
constexpr SchedulerQuery Steam{0x2b2edf,0xe3a0bc,0x2b3e80};
constexpr char GeneralName[]="JOB_THREADS";

inline uintptr_t ConstructorReturn(uintptr_t base,SchedulerQuery layout,
                                   const uint8_t (&code)[14],const char (&name)[sizeof GeneralName]) {
    if(!base || base>UINT32_MAX-layout.nameRva || code[0]!=0x68 || code[5]!=0xe8 ||
       std::memcmp(code+10,"\x8b\xf0\x3b\xf7",4) || std::memcmp(name,GeneralName,sizeof name))return 0;
    uint32_t key=0,displacement=0;
    std::memcpy(&key,code+1,4);
    std::memcpy(&displacement,code+6,4);
    const uint32_t returnRva=layout.pushRva+10;
    if(key!=uint32_t(base+layout.nameRva) || returnRva+displacement!=layout.getterRva)return 0;
    return base+returnRva;
}
}
