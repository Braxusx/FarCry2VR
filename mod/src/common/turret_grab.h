#pragma once
#include <cstdint>
#include <cmath>

namespace fc2vr::turret {
// Generates native Use edges only. Never owns native mount state or position.
struct GrabInput {
    uint64_t now=0, target=0;
    uint64_t generation=0,handGeneration[2]{};
    bool enabled=false, valid=false, blocked=false, mounted=false, handsNear=false;
    bool manualUse=false,transitioning=false,nativeGripUse=false;
    float left=0, right=0;
};
struct GrabResult { bool use=false, claim=false, cancel=false; };
class Grab {
    enum class Phase { Rearm, Ready, Entering, Held, Exiting };
    Phase phase=Phase::Rearm;
    uint64_t deadline=0, target=0, releaseSince=0, exitEarliest=0;
    uint64_t generation=0,handGeneration[2]{};
    bool steadyEntry=false,exitArmed=false;
public:
    void Reset() { *this={}; }
    void Pause() {
        if(phase==Phase::Ready || phase==Phase::Rearm) Reset();
        releaseSince=0;
    }
    bool MountedGrip() const {return phase==Phase::Held;}
    bool EnteringMount() const {return phase==Phase::Entering;}
    bool SteadyEntry() const {return EnteringMount() && steadyEntry;}
    GrabResult Update(const GrabInput& i) {
        const bool changed=generation!=i.generation || handGeneration[0]!=i.handGeneration[0] || handGeneration[1]!=i.handGeneration[1];
        if(changed) {
            Reset();generation=i.generation;handGeneration[0]=i.handGeneration[0];handGeneration[1]=i.handGeneration[1];
        }
        if (!i.enabled || !i.valid || i.blocked || i.manualUse ||
            !std::isfinite(i.left) || !std::isfinite(i.right)) { Reset(); return {false,false,true}; }
        const bool released=i.left<.35f && i.right<.35f;
        const bool both=i.left>.6f && i.right>.6f;
        if(phase==Phase::Entering) steadyEntry=steadyEntry || both;
        if (i.transitioning) {
            if (phase==Phase::Entering && i.now<deadline) return {false,true,true};
            Reset();return {false,false,true};
        }
        if(i.nativeGripUse && !i.mounted && (i.left>.6f || i.right>.6f)
            && (phase==Phase::Ready || phase==Phase::Rearm)) {
            // A boat can own the native Use prompt for its mounted gun.
            // Adopt the ordinary grip pulse, with no second Use edge.
            phase=Phase::Entering;target=i.target;deadline=i.now+2000;exitEarliest=i.now+250;
            steadyEntry=target!=0 || both;
            return {false,true};
        }
        const bool candidate=!i.mounted && i.handsNear && i.target;
        if (phase==Phase::Rearm) {
            if (released) phase=Phase::Ready;
            return {false,candidate,changed};
        }
        if (phase==Phase::Ready) {
            if(!both) {target=deadline=0;return {false,candidate};}
            if (i.mounted) {phase=Phase::Held;exitArmed=true;releaseSince=0;return {false,true};}
            if (target && (target!=i.target || i.now>=deadline)) {Reset();return {false,candidate,true};}
            if (candidate) {
                phase=Phase::Entering;target=i.target;deadline=i.now+2000;
                steadyEntry=true;
                exitEarliest=i.now+250; // leave a released native Use interval after the entry pulse
                return {true,true};
            }
            // The local pose can trail the controller poll by a frame. Only
            // the already selected turret may consume this fresh squeeze.
            if(!target && i.target) {target=i.target;deadline=i.now+150;}
            if(!target) Reset();
            return {false,target!=0};
        }
        if (phase==Phase::Entering) {
            if (i.mounted) {
                target=deadline=0;
                // A tap used to enter often ends before the native animation
                // does. Only two grips held while mounted can arm release-to-exit.
                if(released) {phase=Phase::Ready;return {false,false,true};}
                phase=Phase::Held;exitArmed=both;releaseSince=0;
            }
            else if (i.now>=deadline || (target && i.target && i.target!=target)) { Reset(); return {false,candidate,true}; }
            else return {false,true};
        }
        if (phase==Phase::Held) {
            if (!i.mounted) { Reset(); return {false,candidate,true}; }
            if (both) exitArmed=true;
            if (!released) releaseSince=0;
            else if (!exitArmed) {phase=Phase::Ready;return {false,false};}
            else if (!releaseSince) releaseSince=i.now;
            // Brief debounce avoids sending use twice during entry/grip noise.
            else if (i.now-releaseSince>=80 && i.now>=exitEarliest) {
                phase=Phase::Exiting;deadline=i.now+2000;
                return {true,true};
            }
            return {false,true};
        }
        if (!i.mounted || i.now>=deadline) { Reset();return {false,false,true}; }
        return {false,true};
    }
};
}
