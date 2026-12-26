#pragma once
#include "pose_frame.h"
#include "pose_authority.h"
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace fc2vr::wheel {
using tracking::Vec3;
using tracking::Add;
using tracking::Subtract;
using tracking::Scale;
using tracking::DotProduct;
struct Rim {
    Vec3 center{},right{},up{},normal{};
    float radius=0;
    float nativePhase[2]{};
    bool handlebars=false,leftHanded=false;
};
inline Vec3 RimCross(Vec3 a,Vec3 b) {
    return {a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x};
}
inline Vec3 RimUnit(Vec3 v) {
    const float length=std::sqrt(DotProduct(v,v));
    return std::isfinite(length) && length>.001f?Scale(v,1.f/length):Vec3{};
}
inline Vec3 RimPlane(const Rim& rim,Vec3 v) {
    return {DotProduct(v,rim.right),DotProduct(v,rim.up),0};
}
inline float HandlebarDegrees(float degrees) {
    // Physical end stops on the bar model only. Keep the full hand angle
    // for steering sensitivity, returning through center and stick takeover.
    return std::clamp(degrees,-45.f,45.f);
}
// Two fixed grips turn about the seat's vertical axis. Keep the input basis
// independent of the moving bar angle so turning the model cannot steer it.
inline bool DriverHandlebars(Vec3 left,Vec3 right,Vec3 cabinRight,Vec3 cabinForward,bool leftHanded,Rim& rim) {
    Rim r;
    r.right=RimUnit(cabinRight);
    r.normal=RimUnit(RimCross(r.right,cabinForward));
    if(DotProduct(r.normal,r.normal)<.9f) return false;
    r.up=RimCross(r.normal,r.right);
    r.center=Scale(Add(left,right),.5f);
    const auto span=Subtract(right,left);
    const auto chord=RimPlane(r,span);
    r.radius=.5f*std::hypot(chord.x,chord.y);
    if(!(r.radius>=.18f && r.radius<=.55f && chord.x>.20f && std::fabs(DotProduct(span,r.normal))<.18f)) return false;
    r.nativePhase[1]=std::atan2(chord.y,chord.x);
    r.nativePhase[0]=std::remainder(r.nativePhase[1]+3.14159265f,6.28318531f);
    r.handlebars=true;r.leftHanded=leftHanded;
    rim=r;
    return true;
}
inline Vec3 HandlePosition(const Rim& bar,int physical) {
    const float angle=bar.nativePhase[physical];
    return Add(bar.center,Add(Scale(bar.right,bar.radius*std::cos(angle)),Scale(bar.up,bar.radius*std::sin(angle))));
}
inline bool DriverRim(Vec3 left,Vec3 right,Vec3 cabinRight,Vec3 cabinUp,Vec3 cabinForward,Rim& rim) {
    // The opposed native steering grips bound the wheel. Its upper rim rakes
    // toward the dashboard. Keep the basis tied to the seat, away from head yaw.
    const auto across=RimUnit(cabinRight);
    const auto upright=RimUnit(Add(Scale(cabinUp,.89f),Scale(cabinForward,.46f)));
    const auto normal=RimUnit(RimCross(across,upright));
    if(DotProduct(normal,normal)<.9f) return false;
    Rim r;
    r.center=Scale(Add(left,right),.5f);r.right=across;r.up=RimCross(normal,across);r.normal=normal;
    const auto vector=RimPlane(r,Subtract(right,left));
    r.radius=std::hypot(vector.x,vector.y)*.5f;
    if(!(r.radius>=.10f && r.radius<=.34f)) return false;
    r.nativePhase[1]=std::atan2(vector.y,vector.x);
    r.nativePhase[0]=std::remainder(r.nativePhase[1]+3.14159265f,6.28318531f);
    rim=r;return true;
}
struct Input {
    bool allowed=false, headTracked=false, tracked[2]{};
    double seconds=0; // pose-sample clock; caller checks physical input freshness separately
    uint64_t sequence=0,generation=0,handGeneration[2]{};
    Vec3 head{},hand[2]{},forward{0,0,-1}; // raw XR LOCAL metres, Y up
    float squeeze[2]{};
    float fullLockDegrees=90;
    bool useRim=false;
    Rim rim{};
    bool expectBars=false;
    uint64_t receivedMs=0;
};
struct Output {
    bool engaged=false,held[2]{};
    float axis=0,degrees=0;
    bool rimGrip=false;
    float contactOffset[2]{};
};
enum class SteeringReason : unsigned {
    Holding,Acquired,GripRelease,NotAllowed,HeadTracking,HandTracking,InvalidPose,
    Generation,Clock,Stale,Replay,FrozenGeometry,FrozenRate,Rebased,Count
};
inline const char* SteeringReasonName(SteeringReason reason) {
    static const char* const names[]={"holding","acquired","gripRelease","notAllowed","headTracking",
        "handTracking","invalidPose","generation","clock","stale","replay","frozenGeometry","frozenRate","rebased"};
    const auto n=unsigned(reason);return n<unsigned(SteeringReason::Count)?names[n]:"unknown";
}
struct SteeringDiagnostics { SteeringReason reason=SteeringReason::Holding;float deltaDegrees=0; };
constexpr float CenterDeadZoneDegrees=.35f;

// Left-hand virtual tiller. Lock the tracking-space boat forward axis at
// acquisition so looking over either shoulder cannot reverse the steering.
inline constexpr float TillerRadius=.32f; // estimated pivot to grip in metres
class LeftTiller {
    uintptr_t owner=0;
    uint64_t generation=0,handGeneration=0,last=0;
    Vec3 origin{},axis{};
    bool armed=false,held=false;
public:
    void Reset(){*this={};}
    Output Update(uintptr_t driver,const Input& in,Vec3 forward,uint64_t now){
        const auto hand=in.hand[0];const float grip=in.squeeze[0];
        if(!driver||!in.allowed||!in.headTracked||!in.tracked[0]||
           !std::isfinite(grip)||!std::isfinite(hand.x)||!std::isfinite(hand.y)||!std::isfinite(hand.z)){
            Reset();return {};
        }
        if(owner!=driver||generation!=in.generation||handGeneration!=in.handGeneration[0]||now<last||now-last>250){
            Reset();owner=driver;generation=in.generation;handGeneration=in.handGeneration[0];
        }
        last=now;
        if(grip<.35f){armed=true;held=false;return {};}
        if(armed && grip>.60f){
            armed=false;
            const float length=std::hypot(forward.x,forward.z);
            if(!(length>.1f && std::isfinite(length)))return {};
            axis={forward.x/length,0,forward.z/length};
            held=true;origin=hand;
        }
        if(!held)return {};
        const float travel=DotProduct(Subtract(hand,origin),axis);
        // Visual grip follows raw travel even inside the pad deadband.
        const float angle=std::asin(-std::clamp(travel,-.10f,.10f)/TillerRadius)*57.2957795f;
        return {true,{true,false},-std::copysign(std::clamp((std::fabs(travel)-.01f)/.09f,0.f,1.f),travel),angle};
    }
};
// Latch the first deliberate direction from the grab point. The handle can
// be pushed across the body or away from it, depending on the seated reach.
class BoatLever {
    uintptr_t owner=0;
    uint64_t generation=0,handGeneration=0,pressUntil=0;
    Vec3 origin{},travelAxis{};
    bool armed=false,held=false;
public:
    void Reset(){*this={};}
    void Pause() { if(!held) Reset(); }
    Output Update(uintptr_t driver,const Input& input,bool withinReach,uint64_t now) {
        const auto hand=input.hand[1];const auto squeeze=input.squeeze[1];
        if(!driver || !input.allowed || !input.headTracked || !input.tracked[1]
            || !std::isfinite(hand.x) || !std::isfinite(hand.y) || !std::isfinite(hand.z)
            || !std::isfinite(squeeze)) {Reset();return {};}
        if(driver!=owner || input.generation!=generation || input.handGeneration[1]!=handGeneration) {
            Reset();owner=driver;generation=input.generation;handGeneration=input.handGeneration[1];
        }
        if(squeeze<.35f) {armed=true;held=false;pressUntil=0;return {};}
        if(armed && squeeze>.6f) {armed=false;pressUntil=now+120;}
        if(!held && squeeze>.6f && now<pressUntil && withinReach) {
            held=true;origin=hand;travelAxis={};pressUntil=0;
        }
        if(!held) return {};
        const auto travel=Subtract(hand,origin);
        if(DotProduct(travelAxis,travelAxis)==0) {
            const float horizontal=std::hypot(travel.x,travel.z);
            if(horizontal>=.011f && horizontal>=std::fabs(travel.y)*.70f) {
                const float heading=std::hypot(input.forward.x,input.forward.z);
                const auto forward=std::isfinite(heading) && heading>.1f?Scale(Vec3{input.forward.x,0,input.forward.z},1.f/heading):Vec3{0,0,-1};
                const Vec3 right{-forward.z,0,forward.x};
                const float across=DotProduct(travel,right),along=DotProduct(travel,forward);
                const float dominant=std::fabs(across)>=std::fabs(along)?across:along;
                travelAxis=Scale({travel.x,0,travel.z},std::copysign(1.f,dominant)/horizontal);
            } else if(std::fabs(travel.y)>=.020f) travelAxis={0,1,0};
        }
        const float displacement=DotProduct(travel,travelAxis);
        const float axis=std::copysign(std::clamp((std::fabs(displacement)-.004f)/.061f,0.f,1.f),displacement);
        return {true,{false,true},-axis,0};
    }
};
// A deliberate two-grip acquisition calibrates the virtual wheel at the hands.
// It is not a native mesh collision test. Two-hand separation controls rotation,
// so moving both hands together cannot steer. One hand may then release/regrip.
// The native vehicle still owns steering response, wheel animation and physics.
class Steering {
    static constexpr double ContinuousPoseStep=.1, ResumablePoseStep=.35;
    bool armed[2]{},down[2]{},held[2]{},active=false,rebase=false;
    Vec3 center{},right{1,0,0},normal{0,0,1},previous[2]{},pair{};
    float radius=.2f,angle=0;
    bool rimGrip=false,measured[2]{};
    Rim rimAtGrab{};
    float contactOffset[2]{};
    double last=0,lastBars=0;
    uint64_t receivedMs=0,barMs=0;
    // The XR prediction can run ahead under load. Use the same receipt
    // clock as publication recovery for a held bar, never for a new grab.
    static bool WithinGap(const Input& in,uint64_t since,double predictedStep) {
        if(!since || !in.receivedMs) return predictedStep<=ResumablePoseStep;
        return in.receivedMs>=since && in.receivedMs-since<=authority::BarGapMs;
    }
    uint64_t sequence=0,generation=0,handGeneration[2]{};
    SteeringDiagnostics diagnostic{};
    static bool Finite(Vec3 v) { return std::isfinite(v.x)&&std::isfinite(v.y)&&std::isfinite(v.z); }
    static float Length(Vec3 v) { return std::sqrt(DotProduct(v,v)); }
    Vec3 Project(Vec3 v) const { return {DotProduct(v,right),v.y,0}; }
    static float Delta(Vec3 before,Vec3 after) {
        return -std::atan2(before.x*after.y-before.y*after.x,DotProduct(before,after));
    }
    Output Result(float lock) const {
        Output o;o.engaged=active;o.held[0]=held[0];o.held[1]=held[1];
        if(active) {
            o.rimGrip=rimGrip;o.contactOffset[0]=contactOffset[0];o.contactOffset[1]=contactOffset[1];
            const float degrees=angle*57.2957795f;
            o.degrees=degrees; // unscaled physical angle for bounded response diagnostics
            const float full=std::isfinite(lock)?std::clamp(lock,30.f,180.f):90.f;
            const float value=std::max(0.f,std::fabs(degrees)-CenterDeadZoneDegrees)/(full-CenterDeadZoneDegrees);
            o.axis=std::copysign(std::min(value,1.f),degrees);
        }
        return o;
    }
    Output Cancel(SteeringReason reason) { Reset();diagnostic.reason=reason;return {}; }
    Output Freeze(SteeringReason reason,float lock) {
        // A questionable steering measurement does not revoke a tracked grip.
        // Skip its delta and the next valid delta so a returning pose cannot
        // inject a compensating turn after an ignored spike.
        rebase=true;diagnostic.reason=reason;return Result(lock);
    }
    Output UpdateRim(const Input& in,const bool (&wasHeld)[2],double dt) {
        rimGrip=true;
        // The seat is still owned and the controller is current, but a
        // delayed model publication must neither release nor acquire a hand.
        const bool missingBars=in.expectBars && !(in.rim.radius>0);
        if(missingBars && (!active || !rimAtGrab.handlebars || !WithinGap(in,barMs,in.seconds-lastBars)))
            return Cancel(SteeringReason::FrozenGeometry);
        const auto& rim=missingBars?rimAtGrab:in.rim;
        if(!missingBars && rim.handlebars) {lastBars=in.seconds;barMs=in.receivedMs;}
        if(!(rim.radius>0)) return active?Freeze(SteeringReason::FrozenGeometry,in.fullLockDegrees):Output{};
        // An animated wheel can move down on one grip and back up on
        // the other. Integrating those two apparent rotations adds them.
        // Keep one XR input plane until the last grip releases. The live
        // rim still owns acquisition and the visual contact phase.
        if(!active) rimAtGrab=rim;
        const Rim& basis=rimAtGrab;
        Vec3 radial[2]{};
        bool onArc[2]{},acquired=false;
        for(int i=0;i<2;++i) {
            if(!in.tracked[i] || !Finite(in.hand[i])) continue;
            const auto offset=Subtract(in.hand[i],basis.center);
            radial[i]=RimPlane(basis,offset);
            const float distance=Length(radial[i]);
            const float depth=std::fabs(DotProduct(offset,basis.normal));
            onArc[i]=distance>.045f && std::fabs(distance-basis.radius)<.19f && depth<.23f;
            if(!missingBars && !held[i] && armed[i] && down[i]) {
                const int physical=i^int(rim.leftHanded);
                if(rim.handlebars) {
                    // Unlike a circular wheel, the stem and empty arc aren't handles.
                    if(!(Length(Subtract(in.hand[i],HandlePosition(rim,physical)))<.125f)) continue;
                }
                float phase=rim.nativePhase[physical];
                if(!rim.handlebars) {
                    const auto live=Subtract(in.hand[i],rim.center);
                    const auto point=RimPlane(rim,live);
                    const float r=Length(point);
                    if(!(r>.055f && std::fabs(r-rim.radius)<.083f && std::fabs(DotProduct(live,rim.normal))<.105f)) continue;
                    phase=std::atan2(point.y,point.x);
                }
                held[i]=true;armed[i]=false;
                contactOffset[i]=std::remainder(phase-rim.nativePhase[i],6.28318531f);
                acquired=true;
            }
        }
        active=held[0] || held[1];
        if(!active) return {};
        // A bump can shift just one tracked hand outside the rim. Preserve
        // both grips, but integrate only contacts valid in consecutive samples.
        // A returning contact needs a fresh baseline before it can steer.
        const bool usable[2]={held[0] && onArc[0],held[1] && onArc[1]};
        const bool continuing[2]={usable[0] && wasHeld[0] && measured[0],
                                  usable[1] && wasHeld[1] && measured[1]};
        if(!usable[0] && !usable[1]) return Freeze(SteeringReason::FrozenGeometry,in.fullLockDegrees);
        float delta=0;
        if(usable[0] && usable[1]) {
            const auto chord=Subtract(radial[1],radial[0]);
            if(Length(chord)<.064f)
                return Freeze(SteeringReason::FrozenGeometry,in.fullLockDegrees);
            if(!rebase && continuing[0] && continuing[1]) delta=Delta(pair,chord);
            pair=chord;
        }
        if(!rebase && continuing[0]!=continuing[1]) {
            const int side=continuing[1]?1:0;
            delta=Delta(previous[side],radial[side]);
        }
        diagnostic.deltaDegrees=delta*57.2957795f;
        if(!std::isfinite(delta) || std::fabs(delta)>float(dt)*12.f+.03f)
            return Freeze(SteeringReason::FrozenRate,in.fullLockDegrees);
        if(acquired) diagnostic.reason=SteeringReason::Acquired;
        else if(rebase) diagnostic.reason=SteeringReason::Rebased;
        rebase=false;
        measured[0]=usable[0];measured[1]=usable[1];
        previous[0]=radial[0];previous[1]=radial[1];
        angle=std::clamp(angle+delta,-4.712389f,4.712389f);
        return Result(in.fullLockDegrees);
    }
public:
    void Reset() { *this=Steering{}; }
    void Pause() { if(active) rebase=true; else Reset(); }
    SteeringDiagnostics Diagnostics() const { return diagnostic; }
    Output Update(const Input& in) {
        diagnostic={};
        if(!in.allowed || (in.expectBars && in.rim.radius>0 && !in.rim.handlebars))
            return Cancel(SteeringReason::NotAllowed);
        if(!in.headTracked) return Cancel(SteeringReason::HeadTracking);
        if(!Finite(in.head) || !Finite(in.forward) || !std::isfinite(in.seconds) || !in.sequence)
            return Cancel(SteeringReason::InvalidPose);
        if(sequence && in.sequence<sequence) return Cancel(SteeringReason::Replay);
        for(int i=0;i<2;++i) if(held[i]) {
            if(in.tracked[i] && Finite(in.hand[i]) && std::isfinite(in.squeeze[i])) continue;
            if(!in.useRim) return Cancel(in.tracked[i]?SteeringReason::InvalidPose:SteeringReason::HandTracking);
            held[i]=down[i]=armed[i]=false;
            rebase=true;
        }
        auto resetReason=SteeringReason::Holding;
        if(sequence) {
            const double step=in.seconds-last;
            if(generation!=in.generation || (!in.useRim && (handGeneration[0]!=in.handGeneration[0]
                || handGeneration[1]!=in.handGeneration[1]))) resetReason=SteeringReason::Generation;
            else if(step<0) resetReason=SteeringReason::Clock;
            else if((in.expectBars && active ? !WithinGap(in,receivedMs,step) : step>ResumablePoseStep)
                || (step>ContinuousPoseStep && (!active || in.sequence==sequence))) resetReason=SteeringReason::Stale;
            // A fresh publication can jump past a stalled frame before the
            // host clock's input-gap detector sees it. Keep the established
            // grip and skip that angular delta. The caller still owns freshness.
            else if(step>ContinuousPoseStep) rebase=true;
        }
        if(resetReason!=SteeringReason::Holding) { Reset();diagnostic.reason=resetReason; }
        if(sequence && in.useRim) for(int i=0;i<2;++i) {
            if(handGeneration[i]!=in.handGeneration[i]) {
                held[i]=down[i]=armed[i]=false;
                rebase=true;
            }
        }
        const bool wasHeld[2]={held[0],held[1]};
        // A real button release remains authoritative even if the pose clock
        // or sequence is tied. Only integration is skipped for duplicate poses.
        for(int i=0;i<2;++i) if(held[i] && in.squeeze[i]<.35f) {
            held[i]=down[i]=false;armed[i]=true;diagnostic.reason=SteeringReason::GripRelease;
        }
        if(active && !held[0] && !held[1]) { active=false;angle=0;rebase=false; }
        if(sequence && in.sequence<=sequence) return Result(in.fullLockDegrees);
        // Ignore an untimed pose without moving the integration baseline. Input
        // revocation above still cancels immediately, including on a tied clock.
        if(sequence && in.seconds==last) { sequence=in.sequence;return Result(in.fullLockDegrees); }
        const double dt=sequence?in.seconds-last:0;
        generation=in.generation;handGeneration[0]=in.handGeneration[0];handGeneration[1]=in.handGeneration[1];
        sequence=in.sequence;last=in.seconds;receivedMs=in.receivedMs;
        for(int i=0;i<2;++i) {
            if(!in.tracked[i] || !Finite(in.hand[i]) || !std::isfinite(in.squeeze[i])) {
                held[i]=down[i]=armed[i]=false;continue;
            }
            if(in.squeeze[i]<.35f) { armed[i]=true;down[i]=false;held[i]=false; }
            else if(in.squeeze[i]>.6f) down[i]=true;
        }
        if(active && !held[0] && !held[1]) { active=false;angle=0; }
        if(in.useRim) return UpdateRim(in,wasHeld,dt);
        if(!active) {
            if(!down[0] || !down[1] || !armed[0] || !armed[1]) return {};
            const float len=std::hypot(in.forward.x,in.forward.z);
            if(len<.2f) return {};
            right={-in.forward.z/len,0,in.forward.x/len};
            normal={in.forward.x/len,0,in.forward.z/len};
            center=Add(Scale(in.hand[0],.5f),Scale(in.hand[1],.5f));
            const Vec3 reach=Subtract(center,in.head),span=Subtract(in.hand[1],in.hand[0]);
            const float front=DotProduct(reach,normal);
            pair=Project(span);radius=Length(pair)*.5f;
            if(front<.08f || front>1.1f || reach.y<-.95f || reach.y>.25f
                || radius<.07f || radius>.4f || std::fabs(DotProduct(span,normal))>.30f) return {};
            active=held[0]=held[1]=true;angle=0;rebase=false;diagnostic.reason=SteeringReason::Acquired;
            for(int i=0;i<2;++i) previous[i]=Project(Subtract(in.hand[i],center));
            return Result(in.fullLockDegrees);
        }
        Vec3 radial[2];bool withinReach[2]{};
        for(int i=0;i<2;++i) {
            const Vec3 offset=Subtract(in.hand[i],center);radial[i]=Project(offset);
            const float r=Length(radial[i]);
            withinReach[i]=in.tracked[i] && Finite(in.hand[i]) && r>.04f
                && std::fabs(r-radius)<.18f && std::fabs(DotProduct(offset,normal))<.3f;
            // Reach gates acquire/rejoin a hand; they do not release an already
            // latched grip when the hands translate or the player leans.
            if(withinReach[i] && !held[i] && down[i] && armed[i]) { held[i]=true;previous[i]=radial[i]; }
        }
        float delta=0;
        if(held[0] && held[1]) {
            const Vec3 current=Project(Subtract(in.hand[1],in.hand[0]));
            const float length=Length(current);
            if(!Finite(current) || !std::isfinite(length) || length<.14f)
                return Freeze(SteeringReason::FrozenGeometry,in.fullLockDegrees);
            if(!rebase && wasHeld[0] && wasHeld[1]) delta=Delta(pair,current);
            pair=current;center=Add(Scale(in.hand[0],.5f),Scale(in.hand[1],.5f));
            for(int i=0;i<2;++i) radial[i]=Project(Subtract(in.hand[i],center));
        } else if(held[0] || held[1]) {
            const int side=held[1]?1:0;
            if(!withinReach[side]) return Freeze(SteeringReason::FrozenGeometry,in.fullLockDegrees);
            if(!rebase && wasHeld[side]) delta=Delta(previous[side],radial[side]);
        } else return Cancel(SteeringReason::GripRelease);
        diagnostic.deltaDegrees=delta*57.2957795f;
        if(!std::isfinite(delta)) return Freeze(SteeringReason::FrozenGeometry,in.fullLockDegrees);
        if(dt<=0) return Cancel(SteeringReason::Clock);
        if(std::fabs(delta)>float(dt)*12.f+.03f) return Freeze(SteeringReason::FrozenRate,in.fullLockDegrees);
        if(rebase) { rebase=false;diagnostic.reason=SteeringReason::Rebased; }
        angle=std::clamp(angle+delta,-4.712389f,4.712389f);
        previous[0]=radial[0];previous[1]=radial[1];
        return Result(in.fullLockDegrees);
    }
};
} // namespace fc2vr::wheel
