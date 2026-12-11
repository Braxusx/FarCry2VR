#pragma once
#include <windows.h>
#include <cstddef>
#include <cstdint>

namespace crossbow_reload {
using PatchFn=bool(*)(uintptr_t,const uint8_t*,size_t,void*,void**);
bool Install(HMODULE,PatchFn);
bool Ready();
void SetEnabled(bool enabled);
bool Enabled(); // Requested on a supported engine.
void SetModelReady(bool available);
bool Active(); // The bolt can be rendered and the option is enabled.
// Only the validated local, currently equipped DLC explosive crossbow.
// Also suppresses the arms' prediction that clip-empty means reload-started.
bool ManualOnly(void* weapon);
}
