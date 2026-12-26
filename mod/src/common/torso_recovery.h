#pragma once
#include "late_arm_pose.h"
#include "body_facing.h"

namespace fc2vr::torso {
using namespace tracking;
using namespace presentation;
struct Result {
    Matrix change=Identity();
    float yaw=0,back=0,side=0;
    bool valid=false,apply=false;
};
// Source and destination are proper orthonormal bases. Keep the neck
// stationary so the correction cannot move the view or tracked wrists.
inline Result Fit(Vec3 left,Vec3 right,Vec3 hips,Vec3 neck,Vec3 heading,bool boat) {
    using namespace arm_detail;
    Result r;
    Vec3 forward{},lateral{};
    if(!HeadFacing(heading,forward,lateral) || !detail::Finite(neck))return r;
    auto axis=Subtract(right,left),spine=Subtract(neck,hips);
    float width=Length(axis),height=Length(spine);
    if(!(width>.015f && width<.15f && height>.25f && height<.9f))return r;
    auto up=Scale(spine,1.f/height);
    axis=Scale(axis,1.f/width);
    if(!(std::fabs(DotProduct(axis,up))<.65f))return r;
    auto across=Perpendicular(up,axis);
    auto facing=Cross(up,across);
    const Vec3 vertical{0,0,1};
    r.back=-DotProduct(up,forward);
    r.side=DotProduct(up,lateral);
    Matrix old;
    if(boat) {
        // Correct yaw only. Preserve the seat's actual recline and pitch.
        Vec3 level{},unused{};
        if(!HeadFacing(across,level,unused))return r;
        r.yaw=BodyYawDelta(level,lateral);
        old=Basis(level,Cross(vertical,level),vertical,neck);
        r.apply=std::fabs(r.yaw)>.035f;
    } else {
        old=Basis(across,facing,up,neck);
        r.yaw=BodyYawDelta(across,lateral);
        // Leave ordinary forward crouching, walking sway and nods alone.
        r.apply=r.back>.14f || std::fabs(r.side)>.22f || up.z<0;
    }
    Matrix inverse;
    if(!Inverse(old,inverse))return {};
    r.change=Multiply(inverse,Basis(lateral,forward,vertical,neck));
    if(!detail::Rigid(r.change))return {};
    r.valid=true;
    return r;
}
}
