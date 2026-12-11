#pragma once
#include "../game.h"

namespace fc2 {
DriverPatch InspectDriverPatch(const Game& game);
enum class DriverOperation { ModInstall, ModUninstall, Enable, Restore };
// The caller holds the game's installer lock and has checked for a running game.
bool ChangeDriverPatch(const Game& game,DriverOperation operation,Report& report);
}
