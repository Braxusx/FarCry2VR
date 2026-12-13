#pragma once
#include "gameplay_bindings.h"
#include <cmath>

namespace fc2vr::gameplay_bindings {
constexpr uint32_t Bit(Input input) { return uint32_t(1) << unsigned(input); }
inline bool Down(uint32_t mask,Input input) {
    return input!=Input::Off && ValidInput(input) && (mask&Bit(input))!=0;
}
inline bool PitchDirection(Input input) { return input==Input::RightStickUp || input==Input::RightStickDown; }
inline uint32_t MortarPitchClaim(uint32_t previous,uint32_t down,Input mapSelection,Input reloadSelection) {
    const auto selected=(PitchDirection(mapSelection)?Bit(mapSelection):0)|(PitchDirection(reloadSelection)?Bit(reloadSelection):0);
    return (previous|selected)&down&(Bit(Input::RightStickUp)|Bit(Input::RightStickDown));
}
inline bool Assigned(const Bindings& bindings,Input input) {
    if(input==Input::Off || !ValidInput(input)) return false;
    for(Input assigned:bindings.values) if(assigned==input) return true;
    return false;
}
template<class Hand> uint32_t Physical(const Hand& left,const Hand& right,uint32_t previous) {
    uint32_t mask=0;
    auto set=[&](Input input,bool pressed) { if(pressed) mask|=Bit(input); };
    set(Input::LeftX,left.active && left.btn1);set(Input::LeftY,left.active && left.btn2);
    set(Input::RightA,right.active && right.btn1);set(Input::RightB,right.active && right.btn2);
    set(Input::LeftStickClick,left.active && left.stickClick);
    set(Input::RightStickClick,right.active && right.stickClick);
    set(Input::LeftTrigger,left.active && std::isfinite(left.trigger)
        && left.trigger>(Down(previous,Input::LeftTrigger)?.35f:.6f));
    const bool vertical=right.active && std::isfinite(right.stick.x) && std::isfinite(right.stick.y)
        && std::fabs(right.stick.y)>std::fabs(right.stick.x);
    set(Input::RightStickUp,vertical && right.stick.y>(Down(previous,Input::RightStickUp)?.45f:.7f));
    set(Input::RightStickDown,vertical && right.stick.y<(Down(previous,Input::RightStickDown)?-.45f:-.7f));
    return mask;
}
// Frame-only buttons remain on the physical controller in either hand layout.
inline uint32_t FrameInputs(int side,bool lower,bool upper,bool bumper,bool view) {
    return (lower?Bit(side?Input::RightX:Input::DpadLeft):0u)
        | (upper?Bit(side?Input::RightY:Input::DpadRight):0u)
        | (bumper?Bit(side?Input::RightBumper:Input::LeftBumper):0u)
        | (!side && view?Bit(Input::View):0u);
}
template<class Hand> uint32_t Buttons(const Hand& left,const Hand& right,uint32_t previous) {
    return Physical(left,right,previous) | (left.active?left.extraButtons:0u) | (right.active?right.extraButtons:0u);
}
inline int DirectSlot(const Bindings& map,uint32_t pressed) {
    int pick=-1;
    for(int slot=0;slot<4;++slot) {
        if(!Down(pressed,map[Action(int(Action::Primary)+slot)])) continue;
        if(pick!=-1)return -1; // Simultaneous slot requests are ambiguous.
        pick=slot;
    }
    return pick;
}
// SteamVR reserves the controller's system menu button. Briefly reserve A
// or X for the other hand while retaining ordinary presses and short taps.
class PauseChord {
    enum class Phase { Rearm, Idle, Pending, Passthrough, Consumed };
    static constexpr uint64_t WindowMs=110;
    Phase phase=Phase::Rearm;
    uint64_t since=0;
    unsigned first=0;
public:
    struct Output { unsigned buttons=0; bool start=false; };
    void Reset() { *this={}; }
    Output Update(uint64_t now,unsigned buttons,bool bothActive) {
        if(phase==Phase::Consumed) {
            if(!buttons) phase=Phase::Idle;
            return {};
        }
        if(!bothActive) { Reset();return {buttons}; }
        switch(phase) {
        case Phase::Rearm:
            if(!buttons) phase=Phase::Idle;
            return {};
        case Phase::Idle:
            if(!buttons) return {};
            if(buttons==3) {phase=Phase::Consumed;return {0,true};}
            first=buttons;since=now;phase=Phase::Pending;
            return {};
        case Phase::Pending:
            if(buttons==3 && now>=since && now-since<=WindowMs) {
                phase=Phase::Consumed;
                return {0,true};
            }
            if(buttons==first && now>=since && now-since<WindowMs) return {};
            phase=buttons?Phase::Passthrough:Phase::Idle;
            return {buttons|first};
        case Phase::Passthrough:
            if(!buttons) phase=Phase::Idle;
            return {buttons};
        case Phase::Consumed:
            return {};
        }
        return {};
    }
};
struct TapHold {
    uint64_t started=0;
    bool pressed=false,held=false;
    struct Events { bool tap=false,hold=false; };
    void Reset() { *this={}; }
    Events Update(uint64_t now,bool down,uint64_t delay) {
        Events events;
        if(down) {
            if(!pressed) { pressed=true;held=false;started=now; }
            else if(!held && now>=started && now-started>=delay) { held=true;events.hold=true; }
        } else {
            // Also inspect elapsed time on release: a missing intervening poll
            // cannot turn a long hold into a short tap.
            events.tap=pressed && !held && now>=started && now-started<delay;
            Reset();
        }
        return events;
    }
};
} // namespace fc2vr::gameplay_bindings
