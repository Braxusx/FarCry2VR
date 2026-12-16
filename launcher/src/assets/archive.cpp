#include "reader.h"
#include "../../third_party/lzokay/lzokay.hpp"
#include <windows.h>
#include <bcrypt.h>
#include <fstream>
#include <set>
#include <string_view>

namespace fc2::assets {
std::string Sha256(const void* data, size_t size) {
    std::array<unsigned char, 32> digest{};
    BCRYPT_ALG_HANDLE provider = nullptr;
    Require(BCryptOpenAlgorithmProvider(&provider, BCRYPT_SHA256_ALGORITHM, nullptr, 0) >= 0,
            "Windows SHA-256 is unavailable.");
    NTSTATUS status = BCryptHash(provider, nullptr, 0, static_cast<PUCHAR>(const_cast<void*>(data)),
                                 static_cast<ULONG>(size), digest.data(), digest.size());
    BCryptCloseAlgorithmProvider(provider, 0);
    Require(status >= 0, "Could not verify a game asset.");
    const char* hex = "0123456789abcdef";
    std::string result;
    for (auto byte : digest) {
        result += hex[byte >> 4];
        result += hex[byte & 15];
    }
    return result;
}

bool Matches(const std::filesystem::path& path, const AssetFile& file, bool includeLegacy) {
    std::ifstream stream(path, std::ios::binary | std::ios::ate);
    if (!stream || stream.tellg() != std::streamoff(file.size))
        return false;
    Bytes bytes(file.size);
    stream.seekg(0);
    if (!stream.read(reinterpret_cast<char*>(bytes.data()), bytes.size()))
        return false;
    auto hash = Sha256(bytes);
    return hash == file.generated || (includeLegacy && hash == file.legacy);
}

Archive::Archive(const std::filesystem::path& game) {
    std::set<uint32_t> wanted;
    for (const auto& source : Sources) {
        names.emplace(source.name, &source);
        wanted.insert(source.id);
    }
    for (const auto* stem : {"patch", "worlds/worlds", "common", "downloadcontent/dlc1/entitylibrary", "downloadcontent/dlc1/dlc1"}) {
        const bool retailWorlds = std::string_view(stem) == "worlds/worlds";
        auto base = game / L"Data_Win32" / stem;
        std::ifstream fat(std::filesystem::path(base.wstring() + L".fat"), std::ios::binary);
        std::array<uint32_t, 4> head{};
        if (!fat.read(reinterpret_cast<char*>(head.data()), sizeof(head)) || head[0] != 0x46415432 ||
            head[1] != 5 || head[3] > 2000000)
            continue;
        std::vector<std::array<uint32_t, 4>> index(head[3]);
        if (!fat.read(reinterpret_cast<char*>(index.data()), index.size() * 16)) continue;
        auto storage = std::filesystem::path(base.wstring() + L".dat");
        for (auto [id, meta, size, where] : index) {
            // These recipes use the original worlds graph and flamethrower sound bank.
            if ((id == 0xa95221c9u || id == 0x4b461eb4u) && !retailWorlds)
                continue;
            if (!wanted.count(id) || entries.count(id))
                continue;
            uint32_t codec = meta & 3, packed = size & 0x3fffffff;
            uint32_t length = meta >> 2;
            if (!length && !codec)
                length = packed;
            if (length)
                entries.emplace(id, Location{storage, (uint64_t(where) << 2) | (size >> 30), length,
                                             codec ? packed : length, codec});
        }
    }
}

const Bytes& Archive::Get(const std::string& name) {
    auto cached = decoded.find(name);
    if (cached != decoded.end())
        return cached->second;
    const auto& source = *names.at(name);
    auto found = entries.find(source.id);
    if (found == entries.end())
        throw std::runtime_error("Missing game asset: " + name);
    const auto& loc = found->second;
    if (loc.bytes != source.bytes || loc.packed > 2 * source.bytes + 1024 || loc.codec > 1)
        throw std::runtime_error("Unsupported game asset: " + name);
    std::ifstream stream(loc.data, std::ios::binary);
    Bytes packed(loc.packed), data;
    if (!stream.seekg(static_cast<std::streamoff>(loc.offset)) ||
        !stream.read(reinterpret_cast<char*>(packed.data()), packed.size()))
        throw std::runtime_error("Could not read " + name + " from " + loc.data.filename().string());
    if (loc.codec) {
        data.resize(source.bytes);
        size_t count = 0;
        if (lzokay::decompress(packed.data(), packed.size(), data.data(), data.size(), count) !=
                lzokay::EResult::Success ||
            count != data.size())
            throw std::runtime_error("Could not decompress " + name);
    } else
        data = std::move(packed);
    if (Sha256(data) != source.hash)
        throw std::runtime_error("Unsupported or damaged game asset: " + name);
    return decoded.emplace(name, std::move(data)).first->second;
}

Files Generate(const std::filesystem::path& root, std::vector<std::string>& warnings) {
    Archive archive(root);
    Files files;
    for (auto generate : {MakePoses, MakeProps, MakeSounds, MakeNitroSound, MakeCrossbowBolt, MakeCrossbowGrip, MakeCrossbowShaft}) {
        try {
            generate(archive, files);
        } catch (const std::runtime_error& e) {
            warnings.push_back(std::string("! Optional VR assets: ") + e.what());
        }
    }
    for (const auto& asset : Outputs) {
        const auto it = files.find(asset.name);
        if (it != files.end() && (it->second.size() != asset.size || Sha256(it->second) != asset.generated)) {
            warnings.push_back(std::string("! Could not generate optional asset ") + asset.name);
            files.erase(it);
        }
    }
    return files;
}
} // namespace fc2::assets
