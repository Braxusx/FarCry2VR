// Build the VR hand poses, field props and feedback from the player's retail archives.
#pragma once
#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace fc2::assets {
using Bytes = std::vector<uint8_t>;
using Files = std::map<std::string, Bytes>;

struct AssetFile {
    const char* name;
    size_t size;
    const char* generated;
    const char* legacy;
};
extern const AssetFile Outputs[21];
std::string Sha256(const void* data, size_t size);
inline std::string Sha256(const Bytes& bytes) { return Sha256(bytes.data(), bytes.size()); }
bool Matches(const std::filesystem::path& path, const AssetFile& file, bool includeLegacy = true);
Files Generate(const std::filesystem::path& gameRoot, std::vector<std::string>& warnings);
} // namespace fc2::assets
