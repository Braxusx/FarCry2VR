#pragma once
#include "late_pose.h"
#include "weapon_holsters.h"

namespace fc2vr::body_gear {
using presentation::Matrix;
using tracking::Vec3;
inline constexpr uint32_t ChestKey=0x1630abf4u; // Spine2

// Spine2's native axes are up, forward, left. Preserve the existing adjustable
// right/up/forward coordinates, with the neutral pickup just clear of the shirt.
// The vertical and forward offsets are measured on the avatar, independent of
// the player's current eye height, viewing direction and recenter origin.
inline Vec3 OnChest(holsters::Point p,float scale) {
    return {-.04f+(p.up+.40f)*scale,.17f+(p.forward-.02f)*scale,-p.right*scale};
}
inline Matrix ShellOffset(holsters::Point p,float scale) {
    const auto c=OnChest(p,scale);
    return {0,0,-1,0, 1,0,0,0, 0,-1,0,0, c.x,c.y,c.z,1};
}
inline Matrix Upright(Matrix shell) {
    // The grenade and magazine use local Z for up. A loading shell uses Y.
    for(int c=0;c<3;++c) {
        const float up=shell[4+c];shell[4+c]=-shell[8+c];shell[8+c]=up;
    }
    return shell;
}
struct Pouch {
    holsters::Point center{};
    Matrix world{}; // shell basis at the last verified chest contact
};
struct Space {
    Matrix chest{};
    tracking::GameBasis game{};
    tracking::ReferenceFrame reference{};
    float scale=1;
    tracking::BodyOwner owner{};
    uint64_t roomEpoch=0;

    bool leftHanded=false;
    Pouch Place(holsters::Point p) const {
        if(leftHanded) p.right=-p.right;
        return {p,presentation::Multiply(ShellOffset(p,scale),chest)};
    }
    Vec3 Local(Vec3 world) const {
        return reference.LocalPosition(tracking::Scale(game.ReferencePosition(world),1/scale));
    }
    bool Point(Vec3 local,holsters::Point& result) const {
        const auto world=game.Position(tracking::Scale(reference.Position(local),scale));
        const auto delta=tracking::Subtract(world,{chest[12],chest[13],chest[14]});
        auto axis=[&](int i) { return tracking::DotProduct(delta,{chest[i],chest[i+1],chest[i+2]}); };
        result={-axis(8)/scale,(axis(0)+.04f)/scale-.40f,(axis(4)-.17f)/scale+.02f};
        if(leftHanded) result.right=-result.right;
        return presentation::detail::Finite(delta);
    }
};
}
