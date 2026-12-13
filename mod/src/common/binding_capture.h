#pragma once
#include "gameplay_input.h"
#include <atomic>
#include <iterator>

namespace fc2vr::gameplay_bindings {
inline const wchar_t* Label(Input key,bool frameLeft,bool frameRight,bool index) {
    const bool right=key==Input::RightX || key==Input::RightY || key==Input::RightBumper;
    const bool frame=right?frameRight:frameLeft;
    if(key==Input::LeftX) return frame?L"D-pad down":index?L"Left A":L"Left X";
    if(key==Input::LeftY) return frame?L"D-pad up":index?L"Left B":L"Left Y";
    if(!frame && key>=Input::DpadLeft && ValidInput(key)) {
        constexpr const wchar_t* extra[]={L"Frame left",L"Frame right",L"Frame X",L"Frame Y",L"Frame LB",L"Frame RB",L"Frame View"};
        static_assert(std::size(extra)==size_t(Input::Count)-size_t(Input::DpadLeft));
        return extra[int(key)-int(Input::DpadLeft)];
    }
    constexpr const wchar_t* names[]={L"Off",L"Left X",L"Left Y",L"Right A",L"Right B",L"Support trigger",
        L"R stick up",L"R stick down",L"R stick click",L"L stick click",
        L"D-pad left",L"D-pad right",L"Right X",L"Right Y",L"L bumper",L"R bumper",L"View"};
    static_assert(sizeof(names)/sizeof(*names)==size_t(Input::Count));
    return ValidInput(key)?names[int(key)]:L"Off";
}
// InputSnapshot is sampled before the menu's A/B translation and SteamVR
// chords. The menu thread owns this state, never the XR or XInput producer.
struct Capture {
    enum Phase { Idle, Release, Listen, Drain } phase=Idle;
    enum Event { None, Armed, Conflict, Bound, Cleared, Cancelled, TimedOut };
    struct Sample {
        uint32_t buttons=0;
        bool pointer=false, clear=false, cancel=false, neutral=false;
        unsigned hands=0;
        uint64_t generation=0, gaps=0;
        std::array<uint64_t,2> tracking{};
    };
    Action target=Action::Count;
    uint64_t until=0;
    unsigned hands=0;
    uint64_t generation=0,gaps=0;
    std::array<uint64_t,2> tracking{};
    uint32_t previous=0;
    bool clearArmed=false;
    void Start(Action action,uint64_t now) {
        *this={};phase=Release;target=action;until=now+10000;
    }
    bool Active() const {return phase!=Idle;}
    Event Update(const Sample& s,uint64_t now,Bindings& map) {
        if(phase==Idle)return None;
        if(phase==Drain) {
            // Never leak a held menu control, even after a long press.
            // A resting grip or off-centre stick must not lock the page.
            const bool released=s.hands && s.neutral && (!clearArmed || !s.clear);
            if(released || (now>=until && !s.buttons && !s.pointer && !s.cancel)) phase=Idle;
            return None;
        }
        if(now>=until) {phase=Drain;until=now+1000;return TimedOut;}
        if(!s.hands || hands!=s.hands || generation!=s.generation || gaps!=s.gaps || tracking!=s.tracking) {
            tracking=s.tracking;
            hands=s.hands;generation=s.generation;gaps=s.gaps;phase=Release;
            clearArmed=false;previous=0;
        }
        if(!hands)return None;
        if(!s.clear) clearArmed=true;
        if(phase==Release) {
            if(!s.neutral)return None;
            phase=Listen;
            return Armed;
        }
        if(s.pointer || s.cancel) {phase=Drain;until=now+1500;return Cancelled;}
        const bool clear=clearArmed && s.clear;
        if(!clear && !s.buttons)return None;
        if((clear && s.buttons) || (s.buttons&(s.buttons-1))) {
            phase=Release;clearArmed=false;return Conflict;
        }
        Input chosen=Input::Off;
        if(!clear) for(unsigned i=1;i<unsigned(Input::Count);++i)
            if(s.buttons==Bit(Input(i))) chosen=Input(i);
        phase=Drain;until=now+2000;
        if((!clear && chosen==Input::Off) || !Rebind(map,target,chosen)) return Cancelled;
        return clear?Cleared:Bound;
    }
    template<class Hand,class Stamp>
    Sample Read(const Hand& l,const Hand& r,const Stamp& stamp) {
        Sample s;
        s.hands=unsigned(l.active)|(unsigned(r.active)<<1);
        s.generation=stamp.generation;s.gaps=stamp.publicationGaps;
        s.tracking={stamp.handGeneration[0],stamp.handGeneration[1]};
        s.buttons=Buttons(l,r,previous);previous=s.buttons;
        s.pointer=r.active && r.trigger>.6f;
        s.cancel=l.active && l.menu;
        s.clear=l.active && l.squeeze>.75f;
        // Gripping a physical object before opening the notebook must never
        // clear a row. Treat the squeeze as a command only after release.
        if(l.active && l.squeeze>=.35f && !clearArmed)s.clear=true;
        s.neutral=!s.buttons && !s.cancel && (!l.active ||
            (l.trigger<.2f && std::fabs(l.stick.x)<.3f && std::fabs(l.stick.y)<.3f))
            && (!r.active || (r.trigger<.2f && std::fabs(r.stick.y)<.3f && std::fabs(r.stick.x)<.3f));
        return s;
    }
};

// An expiring lease prevents a closed native page from trapping input.
inline std::atomic<uint64_t> captureUntil{0};
inline bool Capturing(uint64_t now) {return now<captureUntil.load(std::memory_order_relaxed);}
inline void CaptureLease(uint64_t now,bool active) {
    captureUntil.store(active?now+350:0,std::memory_order_relaxed);
}
}
