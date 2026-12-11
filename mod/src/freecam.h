#pragma once
#include <cstdint>
#include <atomic>
#include "common/pose_frame.h"

namespace freecam {
struct Input {
    float moveX=0,moveY=0,turnX=0,turnY=0,up=0,down=0,faster=0,slower=0;
    bool valid=false;
    uint64_t tick=0;
};
struct Config {
    bool enabled=false;
    float speed=3.f,minSpeed=.25f,maxSpeed=30.f,turnDegrees=75.f;
};
void Configure(const Config&);
void SubmitInput(const Input&);
void RequestToggle();
void SetInputCaptured(bool);
// Input, render and player update read the same transition state.
namespace detail {
enum Flag : unsigned { Enabled=1, Requested=2, Transition=4, Active=8, Captured=16 };
inline std::atomic<unsigned> flags{0};
}
inline bool Enabled() { return detail::flags.load() & detail::Enabled; }
inline bool Active() { return detail::flags.load() & detail::Active; }
inline bool FlightOwnsInput() { return detail::flags.load() & (detail::Active | detail::Transition | detail::Requested); }
inline bool BlocksGameplay() { return detail::flags.load() & ~detail::Enabled; }
// Render-thread transition owner. Consume requests only when the world frame
// has a valid native camera and the reversible native safety state is ready.
bool TakeToggleRequest();
void FinishToggle();
bool Requested();
// A queued request or an already-consumed transition awaiting entry/exit.
// Cancellation must call Leave and FinishToggle; input release remains owned
// separately by SetInputCaptured, including after a rejected entry.
bool Pending();
void Enter(const fc2vr::tracking::PoseFrame& native,fc2vr::tracking::Vec3 localHead,uint64_t now);
void Leave();
void Apply(fc2vr::tracking::PoseFrame& view,fc2vr::tracking::Vec3 localHead,
           fc2vr::tracking::Vec3 localForward,uint64_t now,bool tracked);
float Speed();
}
