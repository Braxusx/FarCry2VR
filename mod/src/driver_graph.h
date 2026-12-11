#pragma once
#include <windows.h>
#include <cstdint>

namespace driver_graph {
struct ArchiveMember {
    const wchar_t* live;
    const wchar_t* backup;
    size_t retailSize, driverSize;
    const char* retailHash;
    const char* driverHash;
    const char* legacyHash = nullptr;
};
struct ArchivePair {
    ArchiveMember data, index;
};

inline constexpr ArchivePair Gog{
    {L"patch.dat", L"stock.dat", 9305468, 9425513,
     "9d96e203c61b50cf646c5b30a740ae3022ac646f291da63a485666134afc8b38",
     "f96664a3875e879a34d18ae239b023c13012d83f08dad450a717a563d4c899b8"},
    {L"patch.fat", L"stock.fat", 3460, 3476,
     "550fa0c114a8210eea176f40e83f4a3b16e5e44f79e04c4e81650b87d2bd83ce",
     "a881b8fc25a8e81495add46e14f7c966fa3781eae88c85a4a6f92142618cd708",
     "805dc59d86416f41b6756552d37a10be757e2e299c2f806b552f7239ba0f267f"}
};
inline constexpr ArchivePair Steam{
    {L"patch.dat", L"stock.dat", 10258369, 10378417,
     "7b05bf8460ee8191da0e07a3dbf2b9192e74b9e565ca6e584893496a6f827508",
     "09fc6b487f81da2be59e5d9d4e7bff00c1572601cecaef06f59e410abb4e7043"},
    {L"patch.fat", L"stock.fat", 3476, 3492,
     "d6f16b38ce7aa80b3c232f9b2df3d32d0a2adaec05ea6d8904c818afd5a08402",
     "eb43a4e4bebec1253d6b0b74926b95dc1d906205f108217d292e7f8256e44a59"}
};
// Called once after startup from the game thread, outside loader initialization.
bool Installed(HMODULE engine);
}
