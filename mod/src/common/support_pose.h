#pragma once
#include <algorithm>
#include "late_pose.h"
#include "rifle_reload_rig.h"
#include "launcher_rig.h"

namespace fc2vr::presentation {
class SupportGripIntent {
    static constexpr std::uint64_t ReachWindowMs=250;
    std::uint64_t pressedAt=0;
    bool pending=false;
public:
    void Press(std::uint64_t now) { pressedAt=now;pending=true; }
    void Clear() { pending=false; }
    bool Pending(std::uint64_t now) const { return pending && now>=pressedAt && now-pressedAt<=ReachWindowMs; }
};
inline constexpr std::uint32_t FlareSupportKey=0xb689f8be;
inline bool BoxMagazinePistol(std::uint32_t key) {
    return key==0x08c66af9 || key==0x4e25cb7b || key==0x1caea95c || key==0x2fa6d47e;
}
inline bool SidearmSupport(std::uint32_t key) {
    return BoxMagazinePistol(key) || key==0x926f7164 || key==0x3a634882 || key==FlareSupportKey;
}
inline bool SupportGripReach(Vec3 offset,float radius,float scale,bool sidearm) {
    if(!detail::Finite(offset)||!std::isfinite(radius)||radius<=0||!std::isfinite(scale)||scale<=0)
        return false;
    const float reach=(radius+(sidearm?.03f:0.f))*scale;
    return fc2vr::tracking::DotProduct(offset,offset)<reach*reach;
}
// Captured from the native hand solve BEFORE its two-hand rotation. These are
// controller-local game units, not a new aim/interaction or animation state.
enum class SupportMode { None, Rifle, Pistol, PistolGrip, Pump, Charging };
struct SupportHold {
    SupportMode mode=SupportMode::None;
    Vec3 pivot{},foregrip{};
    float chargingBlend=1;
    bool chargingTrigger=false;
};
// Permit the side of the fore-end as well as the underside, with a small
// allowance above the wrist centre for the thickness of the grasp.
inline bool ForegripApproach(Vec3 handFromGrip,Vec3 weaponUp,float scale) {
    return detail::Finite(handFromGrip)&&detail::Finite(weaponUp)&&std::isfinite(scale)&&scale>0
        && fc2vr::tracking::DotProduct(handFromGrip,weaponUp)<=.05f*scale;
}
inline bool PistolSlideReach(Vec3 handFromSlide,Vec3 forward,Vec3 up,float scale,float radius) {
    using namespace fc2vr::tracking;
    if(!detail::Finite(handFromSlide)||!detail::Finite(forward)||!detail::Finite(up)
        || !std::isfinite(scale) || scale<=0 || !std::isfinite(radius) || radius<=0)
        return false;
    if(DotProduct(handFromSlide,up)<-.028f*scale)return false;
    const float along=std::clamp(DotProduct(handFromSlide,forward),-.055f*scale,.045f*scale);
    const auto gap=Subtract(handFromSlide,Scale(forward,along));
    const float reach=radius*scale;
    return DotProduct(gap,gap)<reach*reach;
}
// Native standing aim frame 0, left wrist in right-wrist space. The
// scoped animations attach to Camera and change this wrist relationship.
inline Vec3 ScopedWeaponForegrip(std::uint32_t key,fc2vr::launchers::Rig launcher=fc2vr::launchers::Rig::None) {
    if(key==DragunovKey)return {.3427f,.0240f,.0316f};
    if(key==AS50Key)return {.4528f,.0463f,.1050f};
    if(key==M1903Key)return {.3626f,.0335f,.1047f};
    if(key==M16Key)return {.27871f,.06256f,.04091f};
    if(launcher==fc2vr::launchers::Rig::Gustaf)return {.1939f,.1367f,-.0475f};
    return {};
}
inline constexpr Vec3 DragunovBoltFromRight{.3311f,.0184f,.0999f};
inline constexpr Vec3 DragunovForegripFromBolt{-.0109f,.0088f,-.0682f};
inline constexpr Vec3 DragunovForwardFromBolt{-.2138f,.9738f,.0772f};

// The Dragunov bolt and foregrip nearly share a station along the receiver.
// Under the grip remains available. On the bolt side, the hand has to reach
// farther forward to acquire the foregrip.
inline bool DragunovBoltSide(Vec3 handFromGrip,Vec3 boltFromGrip,Vec3 forward,float scale) {
    using namespace fc2vr::tracking;
    const float forwardSq=DotProduct(forward,forward);
    if(!detail::Finite(handFromGrip)||!detail::Finite(boltFromGrip)||!std::isfinite(forwardSq)
        ||forwardSq<1e-6f||!std::isfinite(scale)||scale<=0)return false;
    forward=Scale(forward,1/std::sqrt(forwardSq));
    const auto side=Subtract(boltFromGrip,Scale(forward,DotProduct(boltFromGrip,forward)));
    const float sideSq=DotProduct(side,side);
    const auto fromBolt=Subtract(handFromGrip,boltFromGrip);
    const float ahead=DotProduct(fromBolt,forward);
    return sideSq>1e-6f && ahead>=-.11f*scale && ahead<=.15f*scale
        && DotProduct(fromBolt,fromBolt)<.20f*.20f*scale*scale
        && DotProduct(handFromGrip,side)>.014f*scale*std::sqrt(sideSq);
}
inline Vec3 PosePoint(const Matrix& m,Vec3 p) {
    return {p.x*m[0]+p.y*m[4]+p.z*m[8]+m[12],
        p.x*m[1]+p.y*m[5]+p.z*m[9]+m[13],p.x*m[2]+p.y*m[6]+p.z*m[10]+m[14]};
}
// A pump grasp belongs to the weapon, not the empty-hand controller pose.
// Retain the authored wrist relationship and move it by the same hand-local
// displacement used by the fore-end. Native fingers can then ride this wrist.
inline bool CapturePumpHold(const Matrix& right,const Matrix& left,Matrix& output) {
    Matrix inverse;
    if(!detail::Affine(right)||!detail::Affine(left)||!Inverse(right,inverse)) return false;
    const auto relative=Multiply(left,inverse);
    const float span=relative[12]*relative[12]+relative[13]*relative[13]+relative[14]*relative[14];
    if(!detail::Affine(relative)||span<.05f*.05f||span>1.f) return false;
    output=relative;return true;
}
inline bool PosePumpHold(const Matrix& relative,const Matrix& right,Vec3 travel,Matrix& output) {
    if(!detail::Affine(relative)||!detail::Affine(right)||!detail::Finite(travel)
        ||fc2vr::tracking::DotProduct(travel,travel)>.15f*.15f) return false;
    auto local=relative;local[12]+=travel.x;local[13]+=travel.y;local[14]+=travel.z;
    const auto posed=Multiply(local,right);
    if(!detail::Affine(posed)) return false;
    output=posed;return true;
}
// Existing pistol contact offset, expressed in controller axes. The caller
// supplies either the legacy wrist or the calibrated main-hand palm as origin.
inline Vec3 PistolSupportPoint(Vec3 origin,Vec3 right,Vec3 up,Vec3 back) {
    return {origin.x-right.x*.02f-up.x*.07f-back.x*.02f,
        origin.y-right.y*.02f-up.y*.07f-back.y*.02f,
        origin.z-right.z*.02f-up.z*.07f-back.z*.02f};
}
// Preserve the controller-driven wrist orientation, including saved angles,
// while placing the visible support palm at the pistol contact point.
inline bool PlaceSupportPalm(const Matrix& hand,Vec3 localPalm,Vec3 contact,Matrix& out) {
    using namespace fc2vr::tracking;
    if(!detail::Affine(hand)||!detail::Finite(localPalm)||!detail::Finite(contact)
        || DotProduct(localPalm,localPalm)>.15f*.15f) return false;
    const auto shift=Subtract(contact,PosePoint(hand,localPalm));
    auto result=hand;result[12]+=shift.x;result[13]+=shift.y;result[14]+=shift.z;
    if(!detail::Affine(result)) return false;
    out=result;return true;
}
inline bool CaptureSupport(const Matrix& right,Vec3 pivot,Vec3 foregrip,SupportMode mode,SupportHold& output) {
    Matrix inverse{};
    if(!detail::Rigid(right)||!detail::Finite(pivot)||!detail::Finite(foregrip)||!Inverse(right,inverse)) return false;
    SupportHold hold{mode,PosePoint(inverse,pivot),PosePoint(inverse,foregrip)};
    const auto d=fc2vr::tracking::Subtract(hold.foregrip,hold.pivot);
    if(!detail::Finite(hold.pivot)||!detail::Finite(hold.foregrip)||fc2vr::tracking::DotProduct(d,d)>4) return false;
    output=hold;return true;
}
// Reconstruct only the controller frame that drove the captured native solve.
// The rifle uses its existing shortest-arc span rotation about the right palm;
// a pistol keeps left wrist orientation while its support point rides the gun.
inline bool SupportedControllers(const Matrix& right,const Matrix& left,const SupportHold& hold,Matrix& outRight,Matrix& outLeft) {
    using namespace fc2vr::tracking;
    if(!detail::Rigid(right)||!detail::Rigid(left)||!detail::Finite(hold.pivot)||!detail::Finite(hold.foregrip)) return false;
    auto r=right,l=left;
    if(hold.mode==SupportMode::Pistol || hold.mode==SupportMode::PistolGrip) {
        if(hold.mode==SupportMode::PistolGrip) l=right;
        const auto point=PosePoint(right,hold.foregrip);
        l[12]=point.x;l[13]=point.y;l[14]=point.z;
    } else if(hold.mode==SupportMode::Rifle || hold.mode==SupportMode::Pump) {
        const auto pivot=PosePoint(right,hold.pivot);
        auto from=Subtract(PosePoint(right,hold.foregrip),pivot);
        auto to=Subtract({left[12],left[13],left[14]},pivot);
        const float a=DotProduct(from,from),b=DotProduct(to,to);
        if(!std::isfinite(a)||!std::isfinite(b)||a<.0004f||b<.0004f||a>4||b>4) return false;
        from=Scale(from,1/std::sqrt(a));to=Scale(to,1/std::sqrt(b));
        const auto cross=[](Vec3 x,Vec3 y) { return Vec3{x.y*y.z-x.z*y.y,x.z*y.x-x.x*y.z,x.x*y.y-x.y*y.x}; };
        auto axis=cross(from,to);const float sine=std::sqrt(DotProduct(axis,axis));
        const float cosine=DotProduct(from,to);
        if(cosine<-.995f) return false; // an opposite/near-zero span has no stable short arc
        if(sine>1e-5f) {
            axis=Scale(axis,1/sine);
            for(unsigned row=0;row<3;++row) {
                const Vec3 v{right[row*4],right[row*4+1],right[row*4+2]};
                const auto rotated=Add(Add(Scale(v,cosine),Scale(cross(axis,v),sine)),Scale(axis,DotProduct(axis,v)*(1-cosine)));
                r[row*4]=rotated.x;r[row*4+1]=rotated.y;r[row*4+2]=rotated.z;
            }
        }
        r[12]=pivot.x;r[13]=pivot.y;r[14]=pivot.z;
        // Both rifle and pump grasps keep the authored wrist on the weapon.
        // Physical pump travel is already in the source skeleton; a free-left
        // controller rotation here would twist that grip away from its rail.
        l=r;
    }
    if(!detail::Rigid(r)||!detail::Rigid(l)) return false;
    outRight=r;outLeft=l;return true;
}
} // namespace fc2vr::presentation
