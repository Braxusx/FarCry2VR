#pragma once
#include <windows.h>
#include <cstddef>
#include <cstdint>

namespace vehicle_speed {
using PatchFn=bool(*)(uintptr_t,const uint8_t*,size_t,void*,void**);
// All three hooks must verify/install before any effect is enabled. Changes are
// calculation-local: no shared vehicle component or saved tuning is modified.
bool Install(HMODULE,PatchFn);
bool Ready();
void SetEnabled(bool);
}
