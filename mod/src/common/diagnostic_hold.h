#pragma once
#include <cstdint>
namespace fc2vr::diagnostics {
// A held button fires once. Require neutral after entry or an input gap.
struct HoldButton {
    std::uint64_t started = 0, last = 0;
    bool ready = false, pressed = false, fired = false;
    void Reset() { *this = {}; }
    bool Update(std::uint64_t now, bool enabled, bool down) {
        if (!enabled) { Reset(); return false; }
        if (last && (now < last || now - last > 250)) Reset();
        last = now;
        if (!down) { ready = true; pressed = fired = false; return false; }
        if (!ready) return false;
        if (!pressed) { pressed = true; started = now; return false; }
        if (fired || now - started < 1000) return false;
        fired = true;
        return true;
    }
};
}
