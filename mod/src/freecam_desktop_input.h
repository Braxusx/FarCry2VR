#pragma once
namespace freecam::desktop {
using MouseLookGate=bool(*)();
// Hook the system's shared native vtables without replacing any COM vptr.
// Successful 8A/8W factory aliases and live device formats are tracked too.
void ObserveDirectInput(void* directInput,MouseLookGate mouseLook=nullptr);
bool Ready(); // Both system keyboard and mouse state/data adapters installed.
// Call on entry and exit even if the game did not poll either device in flight.
void RequireRelease();
}
