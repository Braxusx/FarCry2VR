#pragma once
#include <windows.h>
#include <cstdint>
#include <cstddef>
namespace physical_scope_native {
using PatchFn=bool(*)(uintptr_t,const uint8_t*,size_t,void*,void**);
using EligibleFn=bool(*)(uintptr_t weapon,uintptr_t graphics);
bool Install(HMODULE,PatchFn,EligibleFn);
bool Ready();
bool CanTrack(uintptr_t weapon,uintptr_t graphics);
void Enable(bool);
bool Enabled();
// Called on the native graphics publication path. Repairs visibility when the
// renderer enables/disables while the native zoom boolean has not changed.
void Maintain(uintptr_t weapon,uintptr_t graphics);
}
