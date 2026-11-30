#pragma once
#include "late_pose.h"
#include "physical_unjam.h"

namespace fc2vr::unjam_pose {
using presentation::Matrix;
using tracking::Vec3;
struct Geometry { Matrix weaponFromRight{}; unjam::Shape shape{};float worldUnitsPerMetre=1; };
inline constexpr float ContactRadius=.050f,MaxSeparation=.30f;
// A persistent kinematic palm: start from the previous collision-safe point,
// not last frame's raw controller position inside the gun. Keep the entry side
// through deep contact, while permitting tangential sliding and withdrawal.
inline Vec3 Resolve(const unjam::Shape& shape,Vec3 safe,Vec3 target) {
    if(!unjam::detail::Valid(shape)||!presentation::detail::Finite(safe)||!presentation::detail::Finite(target))return target;
    if(unjam::detail::Length(tracking::Subtract(target,safe))>MaxSeparation)return target;
    Vec3 point=safe,goal=target;
    for(int pass=0;pass<4;++pass) {
        auto overlap=unjam::Sweep(shape,point,point,ContactRadius);
        if(overlap.touching)point=tracking::Add(overlap.point,tracking::Scale(overlap.normal,.0003f));
        const auto hit=unjam::Sweep(shape,point,goal,ContactRadius);
        if(!hit.touching)return goal;
        point=hit.point;
        const auto remainder=tracking::Subtract(goal,point);
        const float inward=tracking::DotProduct(remainder,hit.normal);
        goal=tracking::Subtract(goal,tracking::Scale(hit.normal,(std::min)(0.f,inward)));
        if(unjam::detail::Length(tracking::Subtract(goal,point))<.00001f)return point;
    }
    return point;
}
inline unjam::Shape MetricShape(const Geometry& g) {
    auto result=g.shape;
    if(!std::isfinite(g.worldUnitsPerMetre)||g.worldUnitsPerMetre<=.01f||result.count>8) return {};
    for(unsigned i=0;i<result.count;++i) {
        result.boxes[i].center=tracking::Scale(result.boxes[i].center,1/g.worldUnitsPerMetre);
        result.boxes[i].half=tracking::Scale(result.boxes[i].half,1/g.worldUnitsPerMetre);
    }
    return result;
}
inline Vec3 Point(const Matrix& m,Vec3 p) {
    return {p.x*m[0]+p.y*m[4]+p.z*m[8]+m[12],
        p.x*m[1]+p.y*m[5]+p.z*m[9]+m[13],p.x*m[2]+p.y*m[6]+p.z*m[10]+m[14]};
}
inline Vec3 Direction(const Matrix& m,Vec3 p) {
    return {p.x*m[0]+p.y*m[4]+p.z*m[8],p.x*m[1]+p.y*m[5]+p.z*m[9],p.x*m[2]+p.y*m[6]+p.z*m[10]};
}
inline bool Local(const Geometry& g,const Matrix& right,Vec3 world,Vec3& local) {
    const auto weapon=presentation::Multiply(g.weaponFromRight,right);
    Matrix inverse;
    if(!std::isfinite(g.worldUnitsPerMetre)||g.worldUnitsPerMetre<=.01f
        ||!presentation::detail::Rigid(weapon)||!presentation::detail::Finite(world)
        ||!presentation::Inverse(weapon,inverse)) return false;
    local=tracking::Scale(Point(inverse,world),1/g.worldUnitsPerMetre);return presentation::detail::Finite(local);
}
inline bool Correction(const Geometry& g,const Matrix& right,Vec3 fromLocal,Vec3 world,Vec3& correction) {
    Vec3 local;
    if(!Local(g,right,world,local)) return false;
    const auto shape=MetricShape(g);
    if(!unjam::detail::Valid(shape)||!presentation::detail::Finite(fromLocal)) return false;
    const auto safe=Resolve(shape,fromLocal,local);
    correction=Direction(presentation::Multiply(g.weaponFromRight,right),tracking::Scale(tracking::Subtract(safe,local),g.worldUnitsPerMetre));
    return presentation::detail::Finite(correction);
}
// Share a small part of the contact displacement with the held gun. Its owning
// hand stays attached; the remainder stops the support palm on the moved surface.
// This changes presentation/held muzzle placement, never raw tracking or physics.
inline Vec3 GunPush(Vec3 correction,float scale) {
    const float distance=unjam::detail::Length(correction);
    if(!std::isfinite(distance)||!std::isfinite(scale)||scale<=.01f||distance<1e-6f)return {};
    return tracking::Scale(correction,-(std::min)(.025f*scale,distance*.30f)/distance);
}
// The source skeleton already contains sourceCorrection. Remove its transported
// contribution before adding the current collision correction, exactly once.
// Both controller pairs share the same small world-relative origin.
inline bool Late(const Geometry& g,const Matrix& oldRight,const Matrix& nowRight,
    const Matrix& oldLeft,Matrix& nowLeft,Vec3 palmInLeft,Vec3 sourceCorrection,const Vec3* sweepStart=nullptr) {
    Vec3 fromLocal;
    if(!Local(g,oldRight,Point(oldLeft,palmInLeft),fromLocal)) return false;
    if(sweepStart) fromLocal=*sweepStart;
    Vec3 currentCorrection;
    if(!Correction(g,nowRight,fromLocal,Point(nowLeft,palmInLeft),currentCorrection)) return false;
    Matrix delta;
    if(!presentation::Delta(oldLeft,nowLeft,presentation::Identity(),delta)) return false;
    const auto transported=Direction(delta,sourceCorrection);
    const auto change=tracking::Subtract(currentCorrection,transported);
    nowLeft[12]+=change.x;nowLeft[13]+=change.y;nowLeft[14]+=change.z;
    return presentation::detail::Rigid(nowLeft);
}
inline bool LatePair(const Geometry& g,const Matrix& oldRight,Matrix& nowRight,
    const Matrix& oldLeft,Matrix& nowLeft,Vec3 palmInLeft,Vec3 sourceCorrection,Vec3 sourcePush,const Vec3* sweepStart=nullptr) {
    Vec3 start;if(!Local(g,oldRight,Point(oldLeft,palmInLeft),start))return false;
    if(sweepStart)start=*sweepStart;
    Vec3 full;
    if(!Correction(g,nowRight,start,Point(nowLeft,palmInLeft),full))return false;
    const auto push=GunPush(full,g.worldUnitsPerMetre),hand=tracking::Add(full,push);
    Matrix leftDelta,rightDelta;
    if(!presentation::Delta(oldLeft,nowLeft,presentation::Identity(),leftDelta)
        ||!presentation::Delta(oldRight,nowRight,presentation::Identity(),rightDelta))return false;
    const auto handChange=tracking::Subtract(hand,Direction(leftDelta,sourceCorrection));
    const auto gunChange=tracking::Subtract(push,Direction(rightDelta,sourcePush));
    nowLeft[12]+=handChange.x;nowLeft[13]+=handChange.y;nowLeft[14]+=handChange.z;
    nowRight[12]+=gunChange.x;nowRight[13]+=gunChange.y;nowRight[14]+=gunChange.z;
    return presentation::detail::Rigid(nowLeft)&&presentation::detail::Rigid(nowRight);
}
} // namespace fc2vr::unjam_pose
