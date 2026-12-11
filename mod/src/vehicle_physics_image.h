#pragma once
#include "gameaddr.h"
#include <windows.h>
#include <cstdint>
#include <cstring>

namespace vehicle_physics {
inline bool Read(uintptr_t address, void* output, size_t size) {
    SIZE_T copied = 0;
    return address && size && address <= UINTPTR_MAX - size &&
        ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(address), output, size, &copied) &&
        copied == size;
}
template<class T> bool Read(uintptr_t address, T& output) {
    return Read(address, &output, sizeof output);
}

struct Image {
    uintptr_t base = 0;
    bool steam = false;
    size_t size = 0;

    bool Identify(HMODULE module) {
        base = reinterpret_cast<uintptr_t>(module);
        IMAGE_DOS_HEADER dos{};
        IMAGE_NT_HEADERS32 nt{};
        if (!gameaddr::Verified() || !Read(base, dos) || dos.e_magic != IMAGE_DOS_SIGNATURE ||
            dos.e_lfanew <= 0 || dos.e_lfanew >= 0x10000 || !Read(base + dos.e_lfanew, nt) ||
            nt.Signature != IMAGE_NT_SIGNATURE || nt.FileHeader.Machine != IMAGE_FILE_MACHINE_I386 ||
            nt.OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR32_MAGIC) return false;
        const int edition = gameaddr::Detect();
        steam = edition == gameaddr::Steam;
        size = nt.OptionalHeader.SizeOfImage;
        return (steam && size == 0x19e8000 && nt.FileHeader.TimeDateStamp == 0x4aae9636) ||
            (edition == gameaddr::GOG && size == 0x192a000 && nt.FileHeader.TimeDateStamp == 0x49fb4bf6);
    }
    uintptr_t Rva(uintptr_t gog, uintptr_t steamRva) const { return steam ? steamRva : gog; }
    template<size_t N> bool Match(uintptr_t rva, const uint8_t (&expected)[N]) const {
        uint8_t bytes[N];
        return rva < size && N <= size - rva && Read(base+rva, bytes, N) && !std::memcmp(bytes, expected, N);
    }
    bool PointsTo(uintptr_t rva, uintptr_t target) const {
        uintptr_t value = 0;
        return Read(base+rva, value) && value == base+target;
    }
    bool Calls(uintptr_t rva, uintptr_t target) const {
        uint8_t opcode = 0;
        int32_t offset = 0;
        return Read(base+rva, opcode) && opcode == 0xe8 && Read(base+rva+1, offset) &&
            rva + 5 + offset == target;
    }
};
}
