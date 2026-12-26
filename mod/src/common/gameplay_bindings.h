#pragma once
#include <array>
#include <cstddef>
#include <cstdint>

namespace fc2vr::gameplay_bindings {
// Persisted integer values: append new inputs/actions instead of renumbering.
// Menu navigation, fire, grips, recenter and calibration stay reserved.
enum class Input { Off, LeftX, LeftY, RightA, RightB, LeftTrigger,
                   RightStickUp, RightStickDown, RightStickClick, LeftStickClick,
                   DpadLeft, DpadRight, RightX, RightY, LeftBumper, RightBumper, View, Count };
enum class Action { Reload, Use, WeaponCycle, Map, Grenade, Jump, Crouch, Heal,
                    Sprint, Primary, Secondary, Special, Melee, Flashlight, Throwable, Count };

// Reserve the physical left click until release, even after a cancelled hold.
struct BodyResetChord {
    enum Phase { Idle, Holding, Release } phase=Idle;
    std::uint64_t since=0;
    bool Update(bool click,bool grips,bool allowed,std::uint64_t now) {
        if(!click) { phase=Idle;return false; }
        if(phase==Release) return false;
        if(!allowed || !grips) {
            if(phase==Holding) phase=Release;
            return false;
        }
        if(phase==Idle) { phase=Holding;since=now; }
        if(now-since<1000) return false;
        phase=Release;
        return true;
    }
};

// Give the other upper face button a short time to join a press. Replay a
// quick single tap for one poll so ordinary map/reload bindings keep working.
struct RecenterChord {
    enum Phase { Idle, Joining, Single, Together, Release } phase=Idle;
    unsigned first=0;
    std::uint64_t since=0;
    struct Result {unsigned buttons; bool recenter;};
    Result Update(unsigned down,std::uint64_t now,unsigned holdMs) {
        if(phase==Release) {
            if(!down) phase=Idle;
            return {0,false};
        }
        if(phase==Together) {
            if(down!=3) phase=down?Release:Idle;
            else if(now-since>=holdMs) {phase=Release;return {0,true};}
            return {0,false};
        }
        if(phase==Single) {
            if(!down) phase=Idle;
            return {down,false};
        }
        if(phase==Idle) {
            if(!down) return {0,false};
            first=down;since=now;phase=Joining;
        }
        if(down==3 && now-since<=120) {phase=Together;since=now;return {0,false};}
        if(down!=first || now-since>=120) {
            phase=down?Single:Idle;
            return {first|down,false};
        }
        return {0,false};
    }
};
static_assert(unsigned(Input::Count)<=32);
constexpr std::size_t kActionCount = std::size_t(Action::Count);
struct Bindings {
    std::array<Input, kActionCount> values{};
    Input& operator[](Action action) { return values[std::size_t(action)]; }
    Input operator[](Action action) const { return values[std::size_t(action)]; }
};
inline constexpr Bindings Defaults() {
    return {{{Input::RightB, Input::RightA, Input::RightStickClick, Input::LeftY,
              Input::LeftTrigger, Input::RightStickUp, Input::RightStickDown, Input::LeftX, Input::LeftStickClick,
              Input::DpadLeft, Input::DpadRight, Input::RightX, Input::RightY,
              Input::LeftBumper, Input::RightBumper}}};
}
inline constexpr bool ValidInput(Input input) {
    return int(input) >= 0 && int(input) < int(Input::Count);
}
inline bool Valid(const Bindings& bindings) {
    uint32_t used = 0;
    for (Input input : bindings.values) {
        if (!ValidInput(input)) return false;
        if (input == Input::Off) continue;
        const uint32_t bit = uint32_t(1) << unsigned(input);
        if (used & bit) return false;
        used |= bit;
    }
    return true;
}
// Moving onto an occupied button swaps its previous owner onto this action's
// old button. Disabling an action never steals another disabled action's slot.
inline bool Rebind(Bindings& bindings, Action action, Input input) {
    if (int(action) < 0 || std::size_t(action) >= kActionCount ||
        !ValidInput(input) || !Valid(bindings)) return false;
    const Input previous = bindings[action];
    if (input != Input::Off) {
        for (std::size_t i = 0; i < kActionCount; ++i) {
            if (i != std::size_t(action) && bindings.values[i] == input) {
                bindings.values[i] = previous;
                break;
            }
        }
    }
    bindings[action] = input;
    return true;
}
// UI controls arrive as complete snapshots. Valid multi-row edits are atomic;
// a single edited row gets ordinary button-menu swap behavior. Ambiguous edits
// fail without changing the output or persisting an order-dependent mapping.
inline bool Resolve(const Bindings& previous, const Bindings& requested, Bindings& output) {
    if (!Valid(previous)) return false;
    if (Valid(requested)) { output = requested; return true; }
    std::size_t changed = kActionCount;
    for (std::size_t i = 0; i < kActionCount; ++i) {
        if (!ValidInput(requested.values[i])) return false;
        if (previous.values[i] != requested.values[i]) {
            if (changed != kActionCount) return false;
            changed = i;
        }
    }
    if (changed == kActionCount) return false;
    Bindings resolved = previous;
    if (!Rebind(resolved, Action(changed), requested.values[changed])) return false;
    output = resolved;
    return true;
}
} // namespace fc2vr::gameplay_bindings
