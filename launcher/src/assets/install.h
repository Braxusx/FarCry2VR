#pragma once
#include "../game.h"
namespace fc2 {
bool GameAssetsCurrent(const Game& game);
bool InstallRuntimeAndAssets(const Game& game, const Blob& proxy, bool foreignProxy, Report& report);
bool RemoveRuntimeAndAssets(const Game& game, bool removeProxy, Report& report);
} // namespace fc2
