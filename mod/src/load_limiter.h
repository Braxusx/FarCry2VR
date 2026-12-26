#pragma once
#include <windows.h>
#include <cstring>
#include <initializer_list>

namespace load_limiter {
// Both FLD operands are on the same page. Leave the shared 30 Hz constant
// intact for all other callers. Install at startup before the loading loop runs.
inline const float interval=1.0f/120.0f;
inline bool Install(HMODULE module,bool steam=false) {
    static_assert(sizeof(void*)==4);
    auto base=reinterpret_cast<unsigned char*>(module);
    auto nt=reinterpret_cast<const IMAGE_NT_HEADERS*>(base+reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
    const unsigned tick=steam?0xe34994:0xdae60c;
    if(nt->OptionalHeader.SizeOfImage<tick+4)return false;
    auto loop=base+(steam?0x33e40d:0x33084d);
    auto original=base+tick;
    const float stock=1.0f/30.0f;
    const unsigned char sleepCall[]={0x6a,2,0xe8,uint8_t(steam?0x09:0xe9),uint8_t(steam?0xb8:0x94),uint8_t(steam?0xcc:0xcd),0xff};
    const unsigned char branch[]={0x8a,0x53,0x0c,0x84,0xd2,0x74,0xab};
    if(memcmp(original,&stock,4) || memcmp(loop+0x13,sleepCall,sizeof sleepCall)
       || memcmp(loop+0x61,branch,sizeof branch))return false;
    auto matches=[&](const void* address){
        for(int offset:{0,0x55}){
            auto op=loop+offset;
            if(op[0]!=0xd9 || op[1]!=5 || memcmp(op+2,&address,4)
               || memcmp(op+6,"\xdf\xf1\xdd\xd8\x76",5) || op[11]!=(offset?0x12:0x5e))return false;
        }
        return true;
    };
    if(!matches(original))return false;
    DWORD prior{},unused{};
    constexpr size_t span=0x55+6;
    if(!VirtualProtect(loop,span,PAGE_EXECUTE_READWRITE,&prior))return false;
    auto set=[&](const void* address){
        memcpy(loop+2,&address,4);
        memcpy(loop+0x57,&address,4);
        return FlushInstructionCache(GetCurrentProcess(),loop,span) && matches(address);
    };
    if(set(&interval) && VirtualProtect(loop,span,prior,&unused))return true;
    set(original);
    VirtualProtect(loop,span,prior,&unused);
    return false;
}
}
