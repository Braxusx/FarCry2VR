#pragma once
#include <windows.h>
#include <cstddef>
#include <cstdint>
#include "common/vehicle_nitro.h"

namespace vehicle_speed {
using PatchFn=bool(*)(uintptr_t,const uint8_t*,size_t,void*,void**);
// All three hooks must verify/install before any effect is enabled. Changes are
// calculation-local: no shared vehicle component or saved tuning is modified.
bool Install(HMODULE,PatchFn);
bool Ready();
void SetEnabled(bool);
bool NitroEnabled();
uint64_t LiftStart(uintptr_t havok,uintptr_t entity);
struct NitroSettings {
    bool enabled=false;
    int percent=50, burstSeconds=10, cooldownSeconds=30;
    fc2vr::nitro::Activation mode=fc2vr::nitro::Activation::HoldDown;
};
void SetNitroSettings(NitroSettings);
struct NitroInputResult {bool started=false,wake=false;};
NitroInputResult NitroInput(bool drivable,bool brake,float stickY);
}
