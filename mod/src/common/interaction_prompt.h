#pragma once
#include <cmath>
#include <cstdint>
#include <cstring>

namespace fc2vr::prompt {
// The game lays out its prompt row in normalized coordinates. Render just
// that row into a compact target, independently of eye resolution and pitch.
constexpr int Width=1024,Height=256,PanelWidth=2048,PanelHeight=1152;
// Measured backing spans y=0.687..0.786 of the original panel.
constexpr int Left=(Width-PanelWidth)/2,Top=Height/2-848;
// Selection precedes the game's first UI draw by a few frames. Give it time
// to supply its own symbol before showing a generic hand.
constexpr unsigned FallbackDelayMs=80;
inline bool NativeIcon(const char* texture) {
    return !std::strcmp(texture,",64x64x77v6#4b9ead2e,") // hand
        || !std::strcmp(texture,",64x64x77v6#95dcc98a,"); // repair
}
// One decision per primary UI pass. A genuine native icon takes priority even
// when its position is left alone. Never manufacture an offer from proximity.
struct Pass {
    bool gameplay=false, hidden=false, native=false, separated=false, backing=false;
    bool NeedsOffer() const { return gameplay && !hidden && !native; }
};

// A small open palm for offers that have no corresponding native draw.
// Premultiplied grayscale works with either RGBA or BGRA HUD swapchains.
constexpr int Side=96;
inline std::uint32_t Pixel(float x,float y) {
    auto unit=[](float v) { return v<0 ? 0.f : v>1 ? 1.f : v; };
    float edge=Side;
    auto stroke=[&](float ax,float ay,float bx,float by,float radius) {
        const float dx=bx-ax,dy=by-ay;
        const float t=unit(((x-ax)*dx+(y-ay)*dy)/(dx*dx+dy*dy));
        const float u=x-ax-t*dx,v=y-ay-t*dy;
        const float d=std::sqrt(u*u+v*v)-radius;
        if(d<edge) edge=d;
    };
    stroke(34,55,30,19,5.6f);
    stroke(47,50,46,12,5.7f);
    stroke(60,52,63,17,5.5f);
    stroke(72,56,79,29,5);
    stroke(38,70,14,43,6);
    stroke(47,58,58,58,19);
    stroke(51,64,55,64,19);
    stroke(46,79,61,79,6);
    const float alpha=.92f*unit(1.f-edge)+.58f*unit(edge)*unit(4.f-edge);
    const auto a=std::uint32_t(255*alpha+.5f);
    const auto gray=std::uint32_t(a*(.10f+.88f*unit(.5f-edge))+.5f);
    return (a<<24) | (gray*0x010101u);
}
}
