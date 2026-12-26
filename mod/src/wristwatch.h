#pragma once
#include "common/pose_authority.h"
#include "common/pose_frame.h"
#include <cstddef>
#include <cstdint>

namespace wristwatch {
using fc2vr::tracking::Vec3;
using Stamp=fc2vr::authority::Stamp;
constexpr float CaseRadius=.01947f;

// The arm solver rebases the bone and the game basis together. Their
// difference already cancels the map origin, even after a grid shift.
inline Vec3 LocalCenter(const fc2vr::tracking::GameBasis& game,
    const fc2vr::tracking::ReferenceFrame& reference,float scale,Vec3 center) {
    return reference.LocalPosition(Scale(game.ReferencePosition(center),1.f/scale));
}

struct Mount {
    Vec3 center{},right{},up{},normal{};
    Stamp source{};
    uintptr_t owner{};
    bool freeRight{};
    Vec3 pinch{};
    bool hasPinch{};
};
struct Display {
    Mount mount{};
    float seconds{},turn{};
    bool gripping{};
};
using Patch=bool (*)(uintptr_t,const uint8_t*,size_t,void*,void**);
bool Install(uintptr_t dunia,bool gog,Patch patch);
bool Ready();
bool Enabled();
void SetEnabled(bool enabled);
bool OnTop();
void SetOnTop(bool top);
// Half-turn around the forearm keeps the dial readable and the grip clockwise.
inline Vec3 FaceCenter(Vec3 origin,Vec3 x,Vec3& up,Vec3& normal,bool top) {
    if(top) {
        up=Scale(up,-1.f);
        normal=Scale(normal,-1.f);
    }
    // Give the case 6 mm more clearance on the back of the wrist.
    const float height=.037685f+(top ? .006f : 0.f);
    return Add(origin,Add(Scale(x,.058312f),
        Add(Scale(normal,height),Scale(up,.001244f))));
}
void Publish(const Mount& mount);
bool Read(const Stamp& stamp,uintptr_t owner,Display& out);
void MarkDrawn();
bool Confirm(const Stamp& stamp,bool down,bool eligible);
bool Capture(const Stamp& stamp,bool eligible,bool rightTracked,bool leftTracked,
    float grip,float trigger,Vec3 point,Vec3 x,Vec3 y);
void CancelInput();
bool OwnsGrip();

}
