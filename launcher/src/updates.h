#pragma once
#include "game.h"
#include <cstdint>

namespace fc2::updates {
inline constexpr char Repo[] = "/Braxusx/FarCry2VR";
inline constexpr std::uint32_t MaxMetadata = 1024 * 1024;
std::string AssetPath(const std::string& version);

struct Release {
    std::string version, digest;
    std::uint32_t size = 0;
    std::string metadata, summary;
};
bool ValidVersion(const std::string& version);
bool Newer(const std::string& candidate, const std::string& current);
bool ParseRelease(const std::string& json, Release& release);
// Returns an empty string when no strictly newer version is known.
std::string Available(const std::string& installed, const std::string& bundled, const Release& latest);
bool CheckLatest(Release& release, std::string& error);
// Follow only a previously installed, newer launcher. An empty game folder keeps the game chooser.
bool OpenUpdatedLauncher(const std::wstring& gameFolder, int show, void* parentWindow = nullptr);
// The target is the version displayed when the player pressed Install, Reinstall or Update.
Report InstallVersion(const Game& game, const std::string& version, const Release& latest);
}
