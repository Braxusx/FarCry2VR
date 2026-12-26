#pragma once
#include "torso_recovery.h"

namespace fc2vr::torso {
using namespace arm_detail;
// Measure chest yaw from the spine itself. The short clavicle line changes
// with the driver's asymmetric reach. Keep the existing pelvis/leg transform.
inline bool Chest(const Matrix& neutral,const Matrix& seated,const Matrix& prior,
                  Vec3 neck,Vec3 heading,Matrix& out,float& residual){
    Matrix inv;
    if(!detail::Affine(seated)||!Inverse(neutral,inv)||!detail::Rigid(prior))return false;
    auto right=Direction({1,0,0},Multiply(Multiply(inv,seated),prior));
    Vec3 side{},unused{},front{},goal{};
    if(!HeadFacing(right,side,unused)||!HeadFacing(heading,front,goal))return false;
    residual=BodyYawDelta(side,goal);
    if(!(std::fabs(residual)<1.05f))return false;
    const Vec3 z{0,0,1};
    if(!Inverse(Basis(side,Cross(z,side),z,neck),inv))return false;
    out=Multiply(prior,Multiply(inv,Basis(goal,front,z,neck)));
    return detail::Rigid(out);
}
struct Elbow {
    Vec3 local{};
    uintptr_t owner=0;
    static bool Plane(Vec3 shoulder,Vec3 elbow,Vec3 wrist,Vec3& axis,Vec3& normal){
        auto u=Subtract(elbow,shoulder),v=Subtract(wrist,elbow);
        float a=Length(u),b=Length(v);
        if(!(a>.05f && b>.05f))return false;
        axis=Scale(u,1/a);
        auto n=Cross(axis,Scale(v,1/b));float length=Length(n);
        if(!(length>.18f))return false;
        normal=Scale(n,1/length);return true;
    }
    bool Roll(uintptr_t rig,bool seated,const Matrix& upper,Vec3 shoulder,Vec3 elbow,Vec3 wrist,float& angle){
        if(owner!=rig)owner=0;
        Vec3 axis{},normal{};
        if(!rig||!detail::Affine(upper)||!Plane(shoulder,elbow,wrist,axis,normal))return false;
        if(!seated){
            Matrix inv;
            if(Inverse(upper,inv)){local=Direction(normal,inv);owner=rig;}
            return false;
        }
        if(owner!=rig)return false;
        const auto current=Perpendicular(axis,Direction(local,upper));
        const auto error=std::atan2(DotProduct(axis,Cross(current,normal)),DotProduct(current,normal));
        if(!std::isfinite(error))return false;
        // Fade near extension and limit the correction to 30 degrees.
        const auto fore=Subtract(wrist,elbow);
        float bend=Length(Cross(axis,fore))/Length(fore);
        angle=std::clamp(error,-.523599f,.523599f)*std::clamp((bend-.18f)/.22f,0.f,1.f);
        return true;
    }
};
}
