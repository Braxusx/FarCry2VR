#pragma once
#include <windows.h>
#include <cstdint>

// All lifecycle calls belong to the same game/render control thread as the
// freecam owner. No native engine functions are called and no code is patched.
namespace freecam_safety {
bool Install(HMODULE dunia);
bool Ready();
bool Enter(uintptr_t pawn);
bool Maintain(uintptr_t pawn); // false ends capture and starts cleanup
void RetryRestore();          // local frame tick retries only a pending restoration
void Leave();                // also call before loading, invalid input, or shutdown
}
