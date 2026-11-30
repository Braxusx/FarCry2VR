#pragma once
#include "native_loading.h"
#include <windows.h>

namespace fc2vr::presentation {

// A failed or partial RPM never supplies a negative observation. This reader
// is private to the loading probe; stack/fault diagnostics keep CopyReadable.
inline bool ReadLoadingProbeBytes(std::uint32_t address,void* out,std::size_t size) {
    if(!address || !out || !size || size>0x21 || address>UINT32_MAX-(size-1))return false;
    const DWORD saved=GetLastError();
    SIZE_T received=0;
    const BOOL ok=ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<const void*>(uintptr_t(address)),
        out,size,&received);
    SetLastError(saved);
    return ok && received==size;
}

template<class FastReader,class GuardedReader>
std::uint32_t ReadActiveLoadingOwnerWithInactiveProbe(FastReader fast,GuardedReader guarded,
                                                       std::uint32_t global,std::uint32_t vtable) {
    if(!global || global>UINT32_MAX-3 || !vtable)return 0;
    std::uint32_t owner=0,confirm=0,type=0;
    unsigned char snapshot[0x21]{};
    if(fast(global,&owner,sizeof owner) && owner && owner<=UINT32_MAX-0x20 &&
       fast(owner,snapshot,sizeof snapshot)) {
        std::memcpy(&type,snapshot,sizeof type);
        // The active byte is native-owned. This negative applies only to this
        // observation and is discarded even if the very next call has the
        // same owner. Re-read the global to reject replacement during RPM.
        if(type==vtable && snapshot[0x20]==0 && fast(global,&confirm,sizeof confirm) && confirm==owner)
            return 0;
    }
    return ReadActiveLoadingOwner(guarded,global,vtable);
}
}
