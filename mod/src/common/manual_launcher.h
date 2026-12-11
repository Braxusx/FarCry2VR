#pragma once
#include <algorithm>
#include "late_pose.h"
#include "pose_frame.h"
#include "pose_authority.h"

namespace fc2vr::launchers {
using namespace fc2vr::tracking;
using fc2vr::presentation::Matrix;

class RoundHold {
    std::uint64_t sample=0,generation=0,left=0,right=0;
    std::uint64_t pendingUntil=0;
    bool down=true;
public:
    bool held=false;
    void Clear() { *this={}; }
    bool Update(const fc2vr::authority::Stamp& stamp,bool eligible,float grip,bool nearBack,
                bool ready=true,bool allowLateReach=false) {
        if(!eligible || generation!=stamp.generation || left!=stamp.handGeneration[0] || right!=stamp.handGeneration[1]) {
            Clear();generation=stamp.generation;left=stamp.handGeneration[0];right=stamp.handGeneration[1];
            if(!eligible)return false;
        }
        if(!stamp.sequence || stamp.sequence<=sample)return false;
        sample=stamp.sequence;
        const bool pressed=grip>(down?.35f:.60f);
        // A grip in the rack can arrive just before its native display round.
        if(!pressed || (!nearBack && !allowLateReach))pendingUntil=0;
        else if(!down)pendingUntil=stamp.receivedMs+(allowLateReach?180:250);
        const bool pickup=ready && nearBack && pendingUntil && stamp.receivedMs<=pendingUntil;
        if(pickup)pendingUntil=0;
        down=pressed;
        held=pressed&&(held||pickup);
        return pickup;
    }
    void Seated() { held=false; }
};
class BreechCycle {
    RoundHold hand;
    fc2vr::authority::SampleCursor cursor;
    float start=0, travel=0;
    bool reachedStop=false;
    std::uint64_t swingStarted=0;
    float swingFraction=0;
    static constexpr std::uint64_t SwingMs=145;
public:
    bool open=false, seated=false;
    bool Held() const {return hand.held;}
    bool Swinging() const {return swingStarted!=0;}
    float Fraction() const {return Swinging()?swingFraction:Held()&&!reachedStop?travel:open?1.f:0.f;}
    bool Ready() const {return seated && !open && !Held() && !Swinging();}
    bool StartSwing(std::uint64_t now) {
        if(!now || Swinging() || Held() || (open && !seated))return false;
        swingFraction=open?1.f:0.f;
        swingStarted=now;
        return true;
    }
    bool AdvanceSwing(std::uint64_t now) {
        if(!Swinging() || now<swingStarted)return false;
        const float t=std::min(float(now-swingStarted)/SwingMs,1.f);
        const float eased=t*t*(3-2*t);
        swingFraction=open?1-eased:eased;
        if(t<1)return false;
        open=!open;
        swingStarted=0;
        return true;
    }
    bool Seat() {
        if(!open || seated || Held() || Swinging())return false;
        seated=true;return true;
    }
    bool Update(const fc2vr::authority::Stamp& stamp,bool eligible,float squeeze,bool inReach,float sweep,
                bool allowLateReach=false) {
        if(Swinging())eligible=false;
        if(!std::isfinite(sweep))eligible=false;
        if(eligible && !cursor.Take(stamp))return false;
        if(hand.Update(stamp,eligible,squeeze,inReach,true,allowLateReach)) {
            start=sweep;travel=open?1.f:0.f;reachedStop=false;
        }
        if(!Held()||reachedStop)return false;
        travel=std::clamp((open?1.f:0.f)+sweep-start,0.f,1.f);
        if(open?travel>.08f:travel<.92f)return false;
        open=!open;
        reachedStop=true;
        return true;
    }
};

class M79Flick {
    fc2vr::authority::Stamp previous{};
    Vec3 previousAim{},startRight{};
    std::uint64_t runStarted=0,enabledSince=0;
    float travel=0;
public:
    bool Update(const fc2vr::authority::Stamp& stamp,bool enabled,bool closing,Vec3 aim,Vec3 right) {
        if(!enabled || !stamp.sequence || !stamp.receivedMs || !stamp.focused || !stamp.synced
            || !std::isfinite(DotProduct(aim,aim)) || !std::isfinite(DotProduct(right,right))) {
            *this={};return false;
        }
        const bool same=fc2vr::authority::SameContext(previous,stamp,0)
            && fc2vr::authority::SameContext(previous,stamp,1);
        if(same && stamp.sequence==previous.sequence)return false;
        const auto now=stamp.receivedMs;
        const auto dt=same?now-previous.receivedMs:0;
        if(!same || dt>45) {
            enabledSince=now;
            runStarted=0;
        }
        const Vec3 turn{previousAim.y*aim.z-previousAim.z*aim.y,
            previousAim.z*aim.x-previousAim.x*aim.z,previousAim.x*aim.y-previousAim.y*aim.x};
        previous=stamp;previousAim=aim;
        if(!dt || dt>45 || now-enabledSince<220)return false;
        if(!runStarted)startRight=right;
        const float pitch=DotProduct(turn,startRight)*(closing?1.f:-1.f);
        // Pitch has to dominate the turn. Yaw and roll do not count.
        if(DotProduct(startRight,right)<.91f || pitch<.8f*std::sqrt(DotProduct(turn,turn))
            || pitch<.0026f*float(dt)) {
            runStarted=0;return false;
        }
        if(!runStarted || now-runStarted>125) {
            runStarted=now-dt;travel=0;
        }
        travel+=std::asin(std::clamp(pitch,0.f,1.f));
        if(travel<.36f || now-runStarted<30)return false;
        *this={};
        return true;
    }
};
// Native RPG standing reload, frame 68. The round's +Y axis follows its
// own socket axis when the authored left hand is in the seating pose.
inline constexpr Matrix RpgRoundGrip={
    -.34840f,-.90760f,-.23425f,0,.09563f,.21419f,-.97210f,0,
    .93246f,-.36108f,.01218f,0,.07363f,.01032f,.13994f,1};

template<class Frame> inline Matrix BackRoundPose(const Frame& f,bool leftHanded=false) {
    const auto yaw=f.bodyHeadingValid?f.transferredBodyYaw:std::atan2(-f.headF[0],-f.headF[2]);
    const Vec3 forward{-std::sin(yaw),0,-std::cos(yaw)},right{std::cos(yaw),0,-std::sin(yaw)};
    const float shoulderSide=leftHanded?.19f:-.19f;
    const auto center=Add(Add({f.headO[0],f.headO[1],f.headO[2]},Scale(forward,-.13f*f.worldScale)),
        {right.x*shoulderSide*f.worldScale,-.17f*f.worldScale,right.z*shoulderSide*f.worldScale});
    const auto r=f.game.Direction(right),u=f.game.Direction({0,1,0}),b=f.game.Direction(Scale(forward,-1));
    const auto p=f.game.Position(center);
    return {r.x,r.y,r.z,0,u.x,u.y,u.z,0,b.x,b.y,b.z,0,p.x,p.y,p.z,1};
}
inline bool BehindNeck(Vec3 hand,const Matrix& back,float scale,bool mortar=false,bool leftHanded=false) {
    if(!std::isfinite(scale)||scale<=0)return false;
    const auto d=Subtract(hand,{back[12],back[13],back[14]});
    const float side=(leftHanded?-1.f:1.f)*DotProduct(d,{back[0],back[1],back[2]})/scale;
    const float up=DotProduct(d,{back[4],back[5],back[6]})/scale;
    const float rear=DotProduct(d,{back[8],back[9],back[10]})/scale;
    if(mortar) {
        // Also accept a reach beside the left ear, where headset cameras
        // can still see the controller. Keep forward reaches off the vest.
        const bool atShoulder=rear>=-.14f || (rear>=-.26f && side<=.05f && up>=-.09f);
        return atShoulder && rear<=.32f && side>=-.36f && side<=.19f && up>=-.28f && up<=.34f;
    }
    // Wider across the support shoulder than forward toward the vest.
    return side>=-.24f && side<=.19f && up>=-.24f && up<=.22f && rear>=-.14f && rear<=.22f;
}
inline bool AtSocket(const Matrix& round,const Matrix& socket,float scale) {
    using fc2vr::presentation::detail::Rigid;
    if(!std::isfinite(scale)||scale<=0||!Rigid(round)||!Rigid(socket))return false;
    const Vec3 axis{socket[4],socket[5],socket[6]},heldAxis{round[4],round[5],round[6]};
    const auto d=Subtract({round[12],round[13],round[14]},{socket[12],socket[13],socket[14]});
    const float travel=DotProduct(d,axis);
    const auto radial=Subtract(d,Scale(axis,travel));
    return travel>-.04f*scale && travel<.16f*scale && DotProduct(radial,radial)<.09f*.09f*scale*scale
        && DotProduct(axis,heldAxis)>.72f;
}
inline constexpr int GustafTubeBone=1,GustafLatchBone=2,GustafBellBone=3,GustafScopeBone=6;
inline bool GustafLine(const Matrix& part,Vec3 localOrigin,Vec3 localAxis,Vec3& origin,Vec3& direction) {
    if(!fc2vr::presentation::detail::Rigid(part))return false;
    const Vec3 x{part[0],part[1],part[2]},y{part[4],part[5],part[6]},z{part[8],part[9],part[10]};
    origin=Add({part[12],part[13],part[14]},Add(Add(Scale(x,localOrigin.x),Scale(y,localOrigin.y)),Scale(z,localOrigin.z)));
    const auto axis=Add(Add(Scale(x,localAxis.x),Scale(y,localAxis.y)),Scale(z,localAxis.z));
    direction=Scale(axis,1.f/std::sqrt(DotProduct(axis,axis)));
    return true;
}
inline bool GustafBore(const Matrix& tube,Vec3& origin,Vec3& direction) {
    // Centre of the front rim in the stock FRAME mesh. FX_FIRE is at
    // the rear, so it is not the projectile's exit.
    return GustafLine(tube,{-.0028f,.7394f,.0990f},{0,1,0},origin,direction);
}
inline bool GustafOptic(const Matrix& scope,Vec3& origin,Vec3& direction) {
    // Authored scope camera in SCOPE_HI space in the steady iron cycle.
    return GustafLine(scope,{0,-.1635f,-.0002f},{0,1,.0038f},origin,direction);
}
inline Vec3 GustafScopedDirection(Vec3 muzzle,Vec3 sight,Vec3 target) {
    const auto delta=Subtract(target,muzzle);
    const float lengthSq=DotProduct(delta,delta);
    // If the reticle meets something alongside or behind the muzzle, keep
    // the sight direction and let the muzzle ray handle the obstruction.
    if(!std::isfinite(lengthSq) || DotProduct(delta,sight)<=.20f)return sight;
    return Scale(delta,1.f/std::sqrt(lengthSq));
}
inline constexpr float GustafRoundNose=.41655f;
inline constexpr std::uint64_t GustafSeatMs=200;

inline bool AtGustafSocket(const Matrix& round,const Matrix& socket,float scale,float* travel=nullptr) {
    using fc2vr::presentation::detail::Rigid;
    if(!std::isfinite(scale)||scale<=0||!Rigid(round)||!Rigid(socket))return false;
    const Vec3 axis{socket[4],socket[5],socket[6]},heldAxis{round[4],round[5],round[6]};
    const auto d=Subtract({round[12],round[13],round[14]},{socket[12],socket[13],socket[14]});
    const float alignment=DotProduct(axis,heldAxis),tail=DotProduct(d,axis);
    if(alignment<.78f || tail>.055f*scale || tail<-.115f)return false;
    // The round follows the hand through most of the bore. Evaluate
    // alignment at the opening only as the tail approaches the socket.
    const auto mouth=Add(d,Scale(heldAxis,std::clamp(-tail/alignment,0.f,GustafRoundNose)));
    const auto radial=Subtract(mouth,Scale(axis,DotProduct(mouth,axis)));
    if(DotProduct(radial,radial)>=.10f*.10f*scale*scale)return false;
    if(travel)*travel=std::max(-tail,0.f);
    return true;
}
inline Matrix GustafBreechPart(int bone,float fraction) {
    // The animation's two moving tracks resolve to SLIDE and CLIP. FRAME
    // holds the tube and furniture, and stays at the live native transform.
    const bool latch=bone==GustafLatchBone;
    const float angle=(latch?-.413f:2.848f)*fraction;
    const float c=std::cos(angle),s=std::sin(angle);
    if(latch)return {1,0,0,0,0,c,s,0,0,-s,c,0,-.088418f,-.453027f,.063351f,1};
    return {c,0,-s,0,0,1,0,0,s,0,c,0,.004204f,-.453859f,.087511f,1};
}
inline bool GustafBellReach(Vec3 hand,const Matrix& bell,float scale) {
    if(!std::isfinite(scale)||scale<=0||!fc2vr::presentation::detail::Rigid(bell))return false;
    const Vec3 axis{bell[4],bell[5],bell[6]};
    const Vec3 hinge{bell[12],bell[13],bell[14]};
    const auto center=Subtract(hinge,Scale({bell[0],bell[1],bell[2]},.045f));
    const auto delta=Subtract(hand,center);
    const float along=DotProduct(delta,axis);
    const auto radial=Subtract(delta,Scale(axis,along));
    const float overhang=(along-std::clamp(along,-.26f,.015f))*(.155f/.135f);
    return DotProduct(radial,radial)+overhang*overhang<.155f*.155f*scale*scale;
}
inline bool GustafLatchReach(Vec3 hand,const Matrix& latch,float scale) {
    if(!std::isfinite(scale)||scale<=0||!fc2vr::presentation::detail::Rigid(latch))return false;
    const Vec3 pivot{latch[12],latch[13],latch[14]},across{latch[0],latch[1],latch[2]};
    const auto delta=Subtract(hand,Add(pivot,Scale(across,.06f)));
    return DotProduct(delta,delta)<.13f*.13f*scale*scale;
}
inline constexpr int M79LatchBone=1,M79BarrelBone=2,M79RoundBone=3,M79MuzzleBone=5;
inline bool M79Bore(const Matrix& barrel,const Matrix& muzzle,Vec3& start,Vec3& direction) {
    using fc2vr::presentation::detail::Rigid;
    if(!Rigid(barrel)||!Rigid(muzzle))return false;
    const Vec3 axis{barrel[4],barrel[5],barrel[6]},muzzleAxis{muzzle[4],muzzle[5],muzzle[6]};
    const Vec3 exit{muzzle[12],muzzle[13],muzzle[14]};
    const auto offset=Subtract(exit,{barrel[12],barrel[13],barrel[14]});
    if(DotProduct(axis,muzzleAxis)<.98f || DotProduct(axis,offset)<.1f)return false;
    start=exit;
    direction=Scale(axis,1.f/std::sqrt(DotProduct(axis,axis)));
    return true;
}
inline Matrix M79BreechPart(int bone,float fraction) {
    // Native reload clip, fully open. The round socket is a child of
    // the barrel, so it travels with the hinge in model space.
    if(bone==M79LatchBone) {
        const float angle=.698f*fraction,c=std::cos(angle),s=std::sin(angle);
        return {c,s,0,0,-s,c,0,0,0,0,1,0,0,.018289f,.084639f,1};
    }
    const float angle=-.812f*fraction,c=std::cos(angle),s=std::sin(angle);
    const Matrix barrel={1,0,0,0,0,c,s,0,0,-s,c,0,0,.146431f,.023314f,1};
    if(bone==M79BarrelBone)return barrel;
    auto socket=fc2vr::presentation::Identity();socket[13]=-.102564f;socket[14]=.035802f;
    return fc2vr::presentation::Multiply(socket,barrel);
}
inline bool AtM79Socket(const Matrix& round,const Matrix& socket,float scale,float* travel=nullptr) {
    using fc2vr::presentation::detail::Rigid;
    if(!std::isfinite(scale)||scale<=0||!Rigid(round)||!Rigid(socket))return false;
    const Vec3 axis{socket[4],socket[5],socket[6]},heldAxis{round[4],round[5],round[6]};
    const auto delta=Subtract({round[12],round[13],round[14]},{socket[12],socket[13],socket[14]});
    const float depth=DotProduct(delta,axis);
    const auto radial=Subtract(delta,Scale(axis,depth));
    if(depth<-.055f || depth>.03f*scale || DotProduct(axis,heldAxis)<.80f
        || DotProduct(radial,radial)>.052f*.052f*scale*scale)return false;
    if(travel)*travel=std::max(-depth,0.f);
    return true;
}
inline float GustafSeatTravel(float travel,std::uint64_t started,std::uint64_t now) {
    if(now<started||now-started>=GustafSeatMs)return 0.f;
    const float remaining=1.f-float(now-started)/float(GustafSeatMs);
    return travel*remaining*remaining;
}
} // namespace fc2vr::launchers
