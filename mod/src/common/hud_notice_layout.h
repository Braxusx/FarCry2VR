#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace fc2vr::hud_notice {
struct Geometry {
    std::int16_t x, y;
    float scaleX, scaleY;
};
inline bool SameGeometry(Geometry lhs, Geometry rhs) {
    return lhs.x==rhs.x && lhs.y==rhs.y && lhs.scaleX==rhs.scaleX && lhs.scaleY==rhs.scaleY;
}
// Magma ScaleState stores its packed, signed authored position separately from
// its float scale. Preserve the intervening property and its native vtable.
inline Geometry ReadGeometry(const std::uint8_t* state) {
    Geometry result;
    std::memcpy(&result.x,state+0x24,2);
    std::memcpy(&result.y,state+0x26,2);
    std::memcpy(&result.scaleX,state+0x2c,4);
    std::memcpy(&result.scaleY,state+0x30,4);
    return result;
}
inline void WriteGeometry(std::uint8_t* state,Geometry value) {
    std::memcpy(state+0x24,&value.x,2);
    std::memcpy(state+0x26,&value.y,2);
    std::memcpy(state+0x2c,&value.scaleX,4);
    std::memcpy(state+0x30,&value.scaleY,4);
}
inline constexpr Geometry FloatingOriginal{130,107,1,1};
inline Geometry FloatingGeometry(float aspect) {
    // The 960x720 page is horizontally padded by the widescreen renderer.
    // Keep its 800-unit feathered backdrop inside narrower native viewports.
    if(!std::isfinite(aspect) || aspect<=0) aspect=4.0f/3.0f;
    const float scale=std::clamp((720*aspect-16)/800,1.0f,1.60f);
    return {static_cast<std::int16_t>(std::lround(480.f-350.f*scale)),
            static_cast<std::int16_t>(std::lround(221.f-30.f*scale)),scale,scale};
}
// The native hidden label is at frame zero. Frame 10 is the held, visible
// label and frame 26 has faded all of the text out. The text cache itself
// retains the preceding line and color even after returning to frame zero.
inline bool FloatingTextVisible(unsigned frame) {return frame>=4 && frame<26;}
} // namespace fc2vr::hud_notice
