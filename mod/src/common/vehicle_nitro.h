#pragma once
#include <cstdint>

namespace fc2vr::nitro {
constexpr uint64_t HoldMs=1000, DoubleFlickMs=1200, RequestMs=1000;
enum class Activation { HoldDown, UpUp, DownDown };

struct Gesture {
    enum class State { NeedsCenter, Armed, Holding };
    State state=State::NeedsCenter;
    uint64_t startedAt=0, firstFlick=0;
    bool hasFirstFlick=false;

    bool Update(uint64_t now,bool eligible,float y,Activation mode) {
        if(!eligible) {
            *this={};
            return false;
        }
        if(mode!=Activation::HoldDown) {
            if(hasFirstFlick && now-firstFlick>DoubleFlickMs) hasFirstFlick=false;
            if(y>-.20f && y<.20f) state=State::Armed;
            const float direction=mode==Activation::UpUp ? y : -y;
            if(state!=State::Armed || direction<.70f) return false;
            state=State::NeedsCenter;
            if(hasFirstFlick) {
                hasFirstFlick=false;
                return true;
            }
            firstFlick=now;
            hasFirstFlick=true;
            return false;
        }
        if(y>-.10f) {
            state=State::Armed;
            return false;
        }
        if(state==State::Armed && y<=-.15f) {
            state=State::Holding;
            startedAt=now;
        }
        if(state!=State::Holding) return false;
        if(now-startedAt<HoldMs) return false;
        state=State::NeedsCenter;
        return true;
    }
};
}
