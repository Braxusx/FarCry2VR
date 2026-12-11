#pragma once
#include <cstdint>

namespace fc2vr::freecam_input {
// Reserve a short single-click interval so a two-stick chord cannot first
// crouch/sprint. Ordinary single holds and short taps are replayed once.
class StickChord {
    enum class Phase { Rearm, Idle, Pending, Passthrough, Consumed };
    Phase phase=Phase::Rearm;
    std::uint64_t since=0;
    unsigned first=0;
public:
    struct Output { unsigned clicks=0;bool toggle=false,reserved=false; };
    void Reset(){*this={};}
    Output Step(std::uint64_t now,unsigned clicks) {
        clicks&=3;
        switch(phase) {
        case Phase::Rearm:
            if(!clicks)phase=Phase::Idle;
            return {0,false,clicks!=0};
        case Phase::Idle:
            if(!clicks)return {};
            if(clicks==3){phase=Phase::Consumed;return {0,true,true};}
            first=clicks;since=now;phase=Phase::Pending;return {0,false,true};
        case Phase::Pending:
            if(clicks==3 && now>=since && now-since<=150){phase=Phase::Consumed;return {0,true,true};}
            if(clicks==first && now>=since && now-since<150)return {0,false,true};
            phase=clicks?Phase::Passthrough:Phase::Idle;
            return {clicks|first};
        case Phase::Passthrough:
            if(!clicks)phase=Phase::Idle;
            return {clicks};
        case Phase::Consumed:
            if(!clicks)phase=Phase::Idle;
            return {0,false,clicks!=0};
        }
        return {};
    }
};

class Gate {
    StickChord chord;
    bool previousActive=false,previousPending=false,waiting=false,previousCaptured=false;
public:
    struct Output { unsigned clicks=0;bool toggle=false,captured=false,flight=false,changed=false; };
    // Missing tracking and held controls never count as release. A fresh full
    // neutral sample separates entry/exit from every gameplay action channel.
    Output Step(std::uint64_t now,unsigned clicks,bool active,bool eligible,bool current,bool neutral,bool newContext=false,bool pending=false) {
        const bool modeChanged=active!=previousActive;
        previousActive=active;
        const bool pendingEnded=previousPending && !pending;
        previousPending=pending;
        // A deferred entry can outlast the initial neutral release. Keep its
        // rearm owner until the transition ends, then require a new neutral
        // sample so a trigger pressed while waiting cannot fire on rejection.
        if(modeChanged || pending || pendingEnded)waiting=true;
        if(newContext || !current) {
            chord.Reset();
            if(active || previousCaptured)waiting=true;
        }
        StickChord::Output pressed{clicks};
        if(current && eligible)pressed=chord.Step(now,clicks);
        else chord.Reset();
        if(pressed.toggle)waiting=true;
        const bool wasWaiting=waiting;
        if(waiting && current && neutral && !pressed.toggle && !pending)waiting=false;
        const bool captured=active || pending || wasWaiting || waiting;
        const bool changed=modeChanged || captured!=previousCaptured || pressed.toggle;
        previousCaptured=captured;
        return {pressed.clicks,pressed.toggle,captured,
            active && eligible && current && !wasWaiting && !pending && !pressed.reserved,changed};
    }
};
}
