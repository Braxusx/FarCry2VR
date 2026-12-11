#include "freecam.h"
#include "common/freecam_motion.h"
#include <windows.h>
#include <atomic>

namespace freecam {

static SRWLOCK inputLock=SRWLOCK_INIT;
static Input input;
static Config config;
static fc2vr::drone::Motion motion;
// Configured at startup before the input devices are created.
void Configure(const Config& value) {
    config=value;
    detail::flags.store(value.enabled ? unsigned(detail::Enabled) : 0u);
}
void SubmitInput(const Input& value) {
    AcquireSRWLockExclusive(&inputLock);
    input=value;
    ReleaseSRWLockExclusive(&inputLock);
}
void RequestToggle() {
    if(Enabled()) detail::flags.fetch_or(detail::Requested);
}
void SetInputCaptured(bool value) {
    if(value == bool(detail::flags.load() & detail::Captured)) return;
    if(value) detail::flags.fetch_or(detail::Captured);
    else detail::flags.fetch_and(~detail::Captured);
}
bool Requested() { return detail::flags.load() & detail::Requested; }
bool Pending() { return detail::flags.load() & (detail::Requested | detail::Transition); }
bool TakeToggleRequest() {
    unsigned old=detail::flags.load();
    while(old & detail::Requested) {
        if(detail::flags.compare_exchange_weak(old,(old & ~detail::Requested) | detail::Transition)) return true;
    }
    return false;
}
void FinishToggle() { detail::flags.fetch_and(~detail::Transition); }
void Enter(const fc2vr::tracking::PoseFrame& native,fc2vr::tracking::Vec3 head,uint64_t now) {
    if(!config.enabled)return;
    if(motion.Enter(native,head,now,{config.speed,config.minSpeed,config.maxSpeed,config.turnDegrees}))
        detail::flags.fetch_or(detail::Active);
}
void Leave() {motion.Leave();detail::flags.fetch_and(~(detail::Active | detail::Requested));}
void Apply(fc2vr::tracking::PoseFrame& view,fc2vr::tracking::Vec3 head,
           fc2vr::tracking::Vec3 forward,uint64_t now,bool tracked) {
    if(!Active())return;
    AcquireSRWLockShared(&inputLock);const auto sample=input;ReleaseSRWLockShared(&inputLock);
    const bool fresh=sample.valid&&sample.tick<=now&&now-sample.tick<=120;
    motion.Apply(view,head,forward,now,tracked,{sample.moveX,sample.moveY,sample.turnX,sample.turnY,
        sample.up,sample.down,sample.faster,sample.slower},fresh);
}
float Speed() {return motion.Speed();}
}
