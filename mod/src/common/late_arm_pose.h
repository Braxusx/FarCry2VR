#pragma once
#include "late_pose.h"
#include <algorithm>

namespace fc2vr::presentation {
// Late skinning retains the native shoulder and elbow topology. A controller
// delta is valid for the wrist/fingers, but rotating an entire shoulder chain
// around that wrist separates weighted shoulder vertices from the torso.
struct ArmPoints {
    Vec3 shoulder{},elbow{},wrist{};
    bool valid=false;
    Vec3 bendHint{}; // unprojected native IK pole in the same rig space as the joints
};
namespace arm_detail {
using namespace fc2vr::tracking;
inline Vec3 Cross(Vec3 a,Vec3 b){return {a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x};}
inline float Length(Vec3 a){return std::sqrt(DotProduct(a,a));}
inline Vec3 Point(Vec3 a,const Matrix& m){return {a.x*m[0]+a.y*m[4]+a.z*m[8]+m[12],a.x*m[1]+a.y*m[5]+a.z*m[9]+m[13],a.x*m[2]+a.y*m[6]+a.z*m[10]+m[14]};}
inline Vec3 Direction(Vec3 a,const Matrix& m){auto r=m;r[12]=r[13]=r[14]=0;return Point(a,r);}
inline Vec3 Perpendicular(Vec3 axis,Vec3 hint){
    auto p=Subtract(hint,Scale(axis,DotProduct(axis,hint)));
    if(Length(p)<1e-5f){const Vec3 safe=std::fabs(axis.x)<.8f?Vec3{1,0,0}:Vec3{0,1,0};p=Subtract(safe,Scale(axis,DotProduct(axis,safe)));}
    return Scale(p,1/Length(p));
}
inline Matrix Basis(Vec3 x,Vec3 y,Vec3 z,Vec3 p){return {x.x,x.y,x.z,0,y.x,y.y,y.z,0,z.x,z.y,z.z,0,p.x,p.y,p.z,1};}
inline bool Segment(Vec3 a,Vec3 b,Vec3 targetA,Vec3 targetB,Vec3 pole,const Matrix& twist,Matrix& out){
    const auto v=Subtract(b,a),next=Subtract(targetB,targetA);const float oldLength=Length(v),newLength=Length(next);
    if(oldLength<.02f||newLength<.005f||newLength>oldLength*3)return false;
    const auto x=Scale(v,1/oldLength),nx=Scale(next,1/newLength),y=Perpendicular(x,pole);
    const auto ny=Perpendicular(nx,Direction(y,twist));
    const auto old=Basis(x,y,Cross(x,y),a),now=Basis(Scale(nx,newLength/oldLength),ny,Cross(nx,ny),targetA);
    Matrix inverse;if(!Inverse(old,inverse))return false;out=Multiply(inverse,now);return detail::Affine(out);
}
}
inline bool ArticulateArm(const ArmPoints& arm,const Matrix& torso,const Matrix& hand,Matrix& upper,Matrix& fore){
    using namespace arm_detail;
    if(!arm.valid||!detail::Finite(arm.shoulder)||!detail::Finite(arm.elbow)||!detail::Finite(arm.wrist))return false;
    const float a=Length(Subtract(arm.elbow,arm.shoulder)),b=Length(Subtract(arm.wrist,arm.elbow));
    if(a<.02f||b<.02f)return false;
    const auto shoulder=Point(arm.shoulder,torso),wrist=Point(arm.wrist,hand),axis=Subtract(wrist,shoulder);
    const float distance=Length(axis);if(distance<.005f)return false;
    const auto direction=Scale(axis,1/distance);
    auto pole=Subtract(Point(arm.elbow,torso),shoulder);
    // Project the native anatomical hint against the current shoulder-to-wrist
    // line. The old elbow already contains a projection against an older wrist.
    const auto hint=Direction(arm.bendHint,torso);
    const auto perpendicular=Subtract(hint,Scale(direction,DotProduct(hint,direction)));
    if(DotProduct(perpendicular,perpendicular)>1e-8f) pole=hint;
    // Preserve the native bend side. Outside reach, extend continuously to the
    // exact current wrist rather than pulling the shoulder off the torso.
    const float solved=(std::max)(std::fabs(a-b)+.0001f,(std::min)(distance,a+b-.0001f));
    const float along=(a*a-b*b+solved*solved)/(2*solved);
    const float height=std::sqrt((std::max)(0.f,a*a-along*along));
    const auto elbow=Add(shoulder,Add(Scale(direction,along*distance/solved),Scale(Perpendicular(direction,pole),height)));
    const auto oldPole=Subtract(arm.elbow,arm.shoulder);
    return Segment(arm.shoulder,arm.elbow,shoulder,elbow,Subtract(arm.wrist,arm.shoulder),torso,upper)
        &&Segment(arm.elbow,arm.wrist,elbow,wrist,oldPole,hand,fore);
}
}
