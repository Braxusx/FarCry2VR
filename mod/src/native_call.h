#pragma once
#include <windows.h>
#include <cstdint>
#include <cstring>

// Replace a single audited near call at startup. Keep the original callee
// available before the redirection can be observed.
namespace native_call {
inline bool Redirect(uintptr_t site, uintptr_t target, void* hook, void** original) {
    if (!site || !target || !hook || !original) return false;
    auto* code=reinterpret_cast<uint8_t*>(site);
    int32_t displacement;
    std::memcpy(&displacement,code+1,sizeof displacement);
    if (code[0]!=0xe8 || site+5+displacement!=target) return false;
    DWORD protection;
    if (!VirtualProtect(code,5,PAGE_EXECUTE_READWRITE,&protection)) return false;
    *original=reinterpret_cast<void*>(target);
    displacement=static_cast<int32_t>(reinterpret_cast<uintptr_t>(hook)-(site+5));
    std::memcpy(code+1,&displacement,sizeof displacement);
    VirtualProtect(code,5,protection,&protection);
    FlushInstructionCache(GetCurrentProcess(),code,5);
    return true;
}
}
