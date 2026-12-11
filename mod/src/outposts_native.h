#pragma once
#include <windows.h>
#include <cstddef>
#include <cstdint>

namespace outposts_native {
struct Callbacks {
    bool (*suppress)(int world,uint64_t)=nullptr;
    void (*spawning)(int world,uint64_t)=nullptr;
    void (*died)(int world,uint64_t)=nullptr;
    bool (*enabled)()=nullptr;
};
using PatchFn=bool(*)(uintptr_t,const uint8_t*,size_t,void*,void**);
// Install once during the existing native-hook startup, before world loading.
// Callbacks are immutable thereafter and run synchronously on native threads.
// They must be thread-safe, not throw, and not mutate native entities/vectors.
// Policy receives the native world observed with each event. Authored IDs can repeat across worlds.
bool Install(HMODULE,const Callbacks&,PatchFn);
bool Ready();
// Audited runtime world-name field, already assigned before sector setup.
// Returns 1/2 only for exact world1/world2; zero means unknown/unavailable.
int QueryWorld();
}
