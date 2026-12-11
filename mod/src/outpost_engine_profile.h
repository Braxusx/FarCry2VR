#pragma once
#include "gameaddr.h"
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace outpost_engine {
struct Profile {
    bool steam;
    uint32_t filter, death, erase, vectorOps, world;
    uint32_t capture, worker, load, newGame, campaignVtable;

    constexpr uint32_t At(uint32_t gog, uint32_t steamRva) const {
        return steam ? steamRva : gog;
    }
};
inline constexpr Profile Gog{false, 0x55a480, 0x68fd90, 0x225ba0, 0xdea6b8, 0x1555da0,
                             0x721e10, 0x1cadc0, 0x728d10, 0x8bb4c0, 0xe15500};
inline constexpr Profile Steam{true, 0x568170, 0x69d680, 0x2284b0, 0xe72be8, 0x16066a0,
                              0x72f2b0, 0x1ccfc0, 0x7361e0, 0x8cbd40, 0xe9d854};
inline const Profile* Select(int edition, uint32_t stamp, uint32_t size) {
    if (edition == gameaddr::GOG && stamp == 0x49fb4bf6 && size == 0x192a000) return &Gog;
    if (edition == gameaddr::Steam && stamp == 0x4aae9636 && size == 0x19e8000) return &Steam;
    return nullptr;
}

// The surrounding instructions are identical in both editions. Encode the
// expected destination for this edition before comparing the complete span.
template<unsigned Offset, std::size_t N>
inline void SetCallTarget(uint8_t (&span)[N], uint32_t start, uint32_t target) {
    static_assert(Offset + 5 <= N, "Relative call must fit the checked instructions");
    const uint32_t displacement = target - (start + Offset + 5);
    std::memcpy(span + Offset + 1, &displacement, sizeof displacement);
}
}
