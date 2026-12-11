#define _WIN32_WINNT 0x0a00
#include "driver_graph.h"
#include <bcrypt.h>
#include <array>
#include <filesystem>
#include <fstream>
#include <vector>

namespace driver_graph {
namespace {
bool Contains(const std::filesystem::path& path, uint64_t size, size_t bytes, const char* expected,
              BCRYPT_ALG_HANDLE algorithm) {
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    if (!input || input.tellg() != static_cast<std::streamoff>(size) || bytes > size) return false;
    std::vector<unsigned char> data(bytes);
    if (!input.seekg(static_cast<std::streamoff>(size - bytes)) ||
        !input.read(reinterpret_cast<char*>(data.data()),static_cast<std::streamsize>(bytes))) return false;
    unsigned char digest[32]{};
    if (BCryptHash(algorithm,nullptr,0,data.data(),static_cast<ULONG>(bytes),digest,sizeof digest)<0) return false;
    constexpr char hex[]="0123456789abcdef";
    for (size_t i=0;i<sizeof digest;++i)
        if (hex[digest[i]>>4]!=expected[i*2] || hex[digest[i]&15]!=expected[i*2+1]) return false;
    return true;
}
struct Algorithm {
    BCRYPT_ALG_HANDLE handle=nullptr;
    ~Algorithm() { if (handle) BCryptCloseAlgorithmProvider(handle,0); }
};
}
bool Installed(HMODULE engine) {
    try {
        wchar_t path[MAX_PATH]{};
        const auto length=engine ? GetModuleFileNameW(engine,path,MAX_PATH) : 0;
        if (!length || length>=MAX_PATH) return false;
        const auto root=std::filesystem::path(path).parent_path().parent_path()/L"Data_Win32";
        // A loose replacement makes the effective graph ambiguous.
        if (std::filesystem::exists(root/L"scripts/engine/objects/pawn/statemachine/vehicles.gosm.xml")) return false;
        Algorithm algorithm;
        if (BCryptOpenAlgorithmProvider(&algorithm.handle,BCRYPT_SHA256_ALGORITHM,nullptr,0)<0) return false;
        // The audited FAT points this exact virtual path at the final, uncompressed
        // member of patch.dat. Only the index and its 120 KB member need to be read.
        for (const auto* pair : {&Gog, &Steam}) {
            if (Contains(root / pair->index.live, pair->index.driverSize, pair->index.driverSize,
                         pair->index.driverHash, algorithm.handle))
                return Contains(root / pair->data.live, pair->data.driverSize, 120045,
                    "301f15103d230e2d3e4403350d0a32c580a208fb24b918a78336ff0d1cce39bf", algorithm.handle);
        }
        return false;
    } catch (...) { return false; }
}
}
