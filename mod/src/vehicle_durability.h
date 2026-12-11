#pragma once
#include <windows.h>
#include <cstddef>
#include <cstdint>

namespace vehicle_durability {
using PatchFn=bool(*)(uintptr_t,const uint8_t*,size_t,void*,void**);
// One guarded native damage-response hook. Only the currently occupied local
// driver's wheeled vehicle is eligible, as validated by vehicle_player.
// Incoming ordinary damage is multiplied by 2/3 before the native part/engine
// health and upgrade calculations. Repairs, drowning and forced destruction
// retain their native paths. No vehicle or shared archetype stat is changed.
bool Install(HMODULE,PatchFn);
bool Ready();
void SetEnabled(bool);
}
