#pragma once
#include <cstdint>

namespace fc2vr::unjam_audio {
enum class Route { None, IthacaClose, PistolRelease };
inline constexpr Route ForWeapon(std::uint32_t key) {
    switch(key) {
    case 0x29630135u:return Route::IthacaClose;
    case 0x08c66af9u:case 0x4e25cb7bu:case 0x1caea95cu:case 0x2fa6d47eu:return Route::PistolRelease;
    default:return Route::None;
    }
}
// Use the accepted native reload-end wrapper, not an AUDIO leaf or jam loop.
// Its three native switch variants all begin promptly (0--50 ms). The reload-
// start wrapper has variants with 0.9 s leading silence, unsuitable for a hit.
inline constexpr std::uint32_t IthacaImpactCue=0x004B27D1u;
} // namespace fc2vr::unjam_audio
