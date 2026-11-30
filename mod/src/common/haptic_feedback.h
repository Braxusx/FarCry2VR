#pragma once
#include <cmath>
#include <cstdint>

namespace fc2vr::haptics {
struct Command {
    bool submit=false;
    float amplitude=0,seconds=0,frequency=0;
};
// Serialize one channel at the adapter. Native continuous rumble may resume
// after a short interaction cue, but cannot overwrite or stop that cue early.
class Channel {
    uint64_t until=0;
    float cue=0;
    bool nativePlaying=false;
public:
    void Reset(){until=0;cue=0;nativePlaying=false;}
    Command Pulse(uint64_t now,float amplitude,float seconds,float frequency) {
        if(!std::isfinite(amplitude)||!std::isfinite(seconds)||!std::isfinite(frequency))return {};
        if(amplitude<=0){Reset();return {true,0,0,0};}
        if(seconds<=0||seconds>10)return {};
        amplitude=amplitude>1?1:amplitude;
        if(now<until&&amplitude<cue)return {}; // Hover cannot truncate an unlock/insert cue.
        until=now+uint64_t(std::ceil(seconds*1000.0));cue=amplitude;
        return {true,amplitude,seconds,frequency>0?frequency:0};
    }
    Command Native(uint64_t now,float amplitude) {
        if(now<until)return {};
        until=0;cue=0;
        if(std::isfinite(amplitude)&&amplitude>.02f){
            nativePlaying=true;return {true,amplitude>1?1:amplitude,.1f,0};
        }
        if(nativePlaying){nativePlaying=false;return {true,0,0,0};}
        return {};
    }
};
}
