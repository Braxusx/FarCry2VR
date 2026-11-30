#pragma once
#include "../game.h"
namespace fc2 {
bool GameAssetsCurrent(const Game& game);
bool InstallGameAssets(const Game& game, Report& report);
bool RemoveGameAssets(const Game& game, Report& report);
} // namespace fc2
