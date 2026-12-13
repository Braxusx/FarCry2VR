#pragma once
#include "notebook_model.h"
#include <cmath>
#include <limits>

namespace fc2vr::notebook_controls {
using notebook::Bit;
using notebook::Id;
constexpr notebook::Mask kMask = Bit(Id::Turning) | Bit(Id::SmoothSpeed) | Bit(Id::MovementDirection)
    | Bit(Id::FullTurn) | Bit(Id::StickPitch) | Bit(Id::ScopeNeedsGrip) | Bit(Id::ThrowArc)
    | Bit(Id::WeaponGrip) | Bit(Id::HolsterLayout) | Bit(Id::HolsterReach) | Bit(Id::HolsterHipDepth) | Bit(Id::HolsterHaptics)
    | Bit(Id::MacheteTrigger) | Bit(Id::PhysicalGrenades) | Bit(Id::Flashlight) | Bit(Id::Rumble)
    | Bit(Id::MotionSteering) | Bit(Id::SteeringLock) | Bit(Id::ArmSwingSprint)
    | Bit(Id::HandbrakeA) | Bit(Id::TurretMotion) | Bit(Id::TurretInvert)
    | []() constexpr { notebook::Mask mask{}; for(auto id:notebook::kBindingIds) mask=mask|Bit(id); return mask; }();

// A changed mapping can acquire authority only after a real neutral sample.
// Invalid/absent input and elapsed time never count as a physical release.
struct ReleaseGate {
    bool waiting = false;
    void Changed() { waiting = true; }
    bool Allow(float value, float neutral, bool current = true) {
        if (!waiting) return true;
        if (current && std::isfinite(value) && value >= 0 && value < neutral) waiting = false;
        return false;
    }
};

// Keep channels independent: a grip held on a physical object must not prevent
// the other hand, buttons, or sticks from navigating the notebook. This filters
// mapped input only; it never edits raw XR poses or native physical holds.
struct HandRearm {
    ReleaseGate trigger, squeeze, stick, stickClick, button1, button2, menu;
    uint32_t blockedExtras=0;
    uint32_t FilterExtras(uint32_t held,bool active) {
        if(!active) return 0;
        blockedExtras&=held;
        return held & ~blockedExtras;
    }
    void Changed() {
        blockedExtras=~uint32_t(0);
        trigger.Changed(); squeeze.Changed(); stick.Changed(); stickClick.Changed();
        button1.Changed(); button2.Changed(); menu.Changed();
    }
    template<class Hand> void Filter(Hand& hand) {
        if (!trigger.Allow(hand.trigger, .15f, hand.active)) hand.trigger = 0;
        if (!squeeze.Allow(hand.squeeze, .35f, hand.active)) hand.squeeze = 0;
        const float magnitude = std::isfinite(hand.stick.x) && std::isfinite(hand.stick.y)
            ? (std::fabs(hand.stick.x) > std::fabs(hand.stick.y) ? std::fabs(hand.stick.x) : std::fabs(hand.stick.y))
            : std::numeric_limits<float>::quiet_NaN();
        if (!stick.Allow(magnitude, .25f, hand.active)) hand.stick.x = hand.stick.y = 0;
        if (!stickClick.Allow(hand.stickClick ? 1.f : 0.f, .5f, hand.active)) hand.stickClick = false;
        if (!button1.Allow(hand.btn1 ? 1.f : 0.f, .5f, hand.active)) hand.btn1 = false;
        if (!button2.Allow(hand.btn2 ? 1.f : 0.f, .5f, hand.active)) hand.btn2 = false;
        if (!menu.Allow(hand.menu ? 1.f : 0.f, .5f, hand.active)) hand.menu = false;
    }
};
}
