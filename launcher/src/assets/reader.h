#pragma once
#include "assets.h"
#include <array>
#include <cstring>
#include <stdexcept>
#include <type_traits>
#include <unordered_map>

namespace fc2::assets {
inline void Require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}

template <class T> T Read(const Bytes& data, size_t pos) {
    static_assert(std::is_trivially_copyable_v<T>);
    Require(pos <= data.size() && sizeof(T) <= data.size() - pos, "Incomplete game asset.");
    T value;
    std::memcpy(&value, data.data() + pos, sizeof(value));
    return value;
}
template <class T> void Append(Bytes& output, T value) {
    const auto* bytes = reinterpret_cast<const uint8_t*>(&value);
    output.insert(output.end(), bytes, bytes + sizeof(value));
}
struct Source {
    const char* name;
    uint32_t id, bytes;
    const char* hash;
};
extern const std::vector<Source> Sources;

class Archive {
    struct Location {
        std::filesystem::path data;
        uint64_t offset;
        uint32_t bytes, packed, codec;
    };
    std::unordered_map<std::string, const Source*> names;
    std::unordered_map<uint32_t, Location> entries;
    std::map<std::string, Bytes> decoded;

  public:
    explicit Archive(const std::filesystem::path& game);
    const Bytes& Get(const std::string& name);
};
Bytes MakeDriverGraph(const std::filesystem::path& gameRoot);
void MakePoses(Archive& archive, Files& files);
void MakeProps(Archive& archive, Files& files);
void MakeCrossbowGrip(Archive& archive, Files& files);
void MakeCrossbowShaft(Archive& archive, Files& files);
void MakeCrossbowBolt(Archive& archive, Files& files);
void MakeSounds(Archive& archive, Files& files);
void MakeNitroSound(Archive& archive, Files& files);
} // namespace fc2::assets
