#pragma once
#include <windows.h>
#include <cstdint>
#include <cstddef>

namespace fc2vr::diagnostics {
// Fault/hang reporting must not dereference the inspected stack/code itself.
// MEM_COMMIT alone also includes guard and inaccessible pages. In particular,
// probing a guard page consumes the guard even when the read fails.
inline size_t CopyReadable(uintptr_t address,void* destination,size_t capacity) {
    const DWORD savedError=GetLastError();
    size_t copied=0;
    while(address && destination && copied<capacity) {
        MEMORY_BASIC_INFORMATION region{};
        if(!VirtualQuery(reinterpret_cast<const void*>(address),&region,sizeof region)
            || region.State!=MEM_COMMIT || (region.Protect&(PAGE_GUARD|PAGE_NOACCESS))) break;
        constexpr DWORD readable=PAGE_READONLY|PAGE_READWRITE|PAGE_WRITECOPY
            |PAGE_EXECUTE_READ|PAGE_EXECUTE_READWRITE|PAGE_EXECUTE_WRITECOPY;
        if(!(region.Protect&readable)) break;
        const auto base=reinterpret_cast<uintptr_t>(region.BaseAddress);
        if(address<base || address-base>=region.RegionSize) break;
        const size_t available=region.RegionSize-(address-base);
        const size_t length=available<capacity-copied?available:capacity-copied;
        SIZE_T received=0;
        const BOOL ok=ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<const void*>(address),
            static_cast<unsigned char*>(destination)+copied,length,&received);
        if(received>length) break;
        copied+=received;
        if(!ok || received!=length || address>UINTPTR_MAX-received) break;
        address+=received;
    }
    SetLastError(savedError);
    return copied;
}
}
