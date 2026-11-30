#pragma once
#include "pose_frame.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <initializer_list>

namespace fc2vr::unjam {
using tracking::Vec3;
using tracking::Add;
using tracking::Subtract;
using tracking::Scale;
using tracking::DotProduct;
inline constexpr float PalmRadius=.035f,MaxCorrection=.12f;
struct Box { Vec3 center{},half{}; };
struct Shape { Box boxes[8]{};unsigned count=0; };
struct Contact {
    bool touching=false,swept=false;
    float fraction=1;
    // Point is the collision-safe palm centre, not a native mesh vertex.
    // Correction is bounded for presentation; it never changes tracked input.
    Vec3 point{},normal{},correction{};
};
namespace detail {
inline float Component(Vec3 v,int i){return i==0?v.x:i==1?v.y:v.z;}
inline void Component(Vec3& v,int i,float x){if(i==0)v.x=x;else if(i==1)v.y=x;else v.z=x;}
inline bool Finite(Vec3 v){return std::isfinite(v.x)&&std::isfinite(v.y)&&std::isfinite(v.z);}
inline float Length(Vec3 v){return std::sqrt(DotProduct(v,v));}
inline Vec3 Cross(Vec3 a,Vec3 b){return {a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x};}
inline bool Unit(Vec3 in,Vec3& out){const float n=Length(in);if(!Finite(in)||n<.8f||n>1.2f)return false;out=Scale(in,1/n);return true;}
inline Vec3 Closest(const Box& b,Vec3 p){
    Vec3 q;for(int i=0;i<3;++i)Component(q,i,(std::max)(Component(b.center,i)-Component(b.half,i),(std::min)(Component(b.center,i)+Component(b.half,i),Component(p,i))));return q;
}
inline bool Valid(const Shape& s){
    if(!s.count||s.count>8)return false;
    for(unsigned i=0;i<s.count;++i){const auto& b=s.boxes[i];if(!Finite(b.center)||!Finite(b.half)||b.half.x<=0||b.half.y<=0||b.half.z<=0)return false;}
    return true;
}
inline Contact At(const Box& b,Vec3 p,float radius){
    Contact out;const Vec3 nearest=Closest(b,p),delta=Subtract(p,nearest);const float d2=DotProduct(delta,delta);
    if(d2>radius*radius+1e-8f)return out;
    out.touching=true;out.point=p;out.fraction=0;
    if(d2>1e-12f){const float d=std::sqrt(d2);out.normal=Scale(delta,1/d);out.point=Add(nearest,Scale(out.normal,radius));}
    else {
        // Inside a box: use its nearest face. Equal distances have stable order.
        float distance=1e9f;int axis=0;float sign=1;
        for(int i=0;i<3;++i){const float v=Component(p,i)-Component(b.center,i),d=Component(b.half,i)-std::fabs(v);if(d<distance){distance=d;axis=i;sign=v<0?-1.f:1.f;}}
        Component(out.normal,axis,sign);out.point=Add(p,Scale(out.normal,distance+radius));
    }
    return out;
}
// Squared distance from a segment to an AABB is a quadratic between the six
// face crossings. Solve those intervals exactly: expanding a box by radius
// alone would incorrectly report its square corners as palm contacts.
inline Contact BoxSweep(const Box& b,Vec3 from,Vec3 to,float radius){
    auto start=At(b,from,radius);if(start.touching)return At(b,to,radius).touching?At(b,to,radius):Contact{};
    const Vec3 velocity=Subtract(to,from);float breaks[8]={0,1};unsigned n=2;
    for(int axis=0;axis<3;++axis){
        const float v=Component(velocity,axis);if(std::fabs(v)<1e-8f)continue;
        for(float sign:{-1.f,1.f}){const float t=(Component(b.center,axis)+sign*Component(b.half,axis)-Component(from,axis))/v;if(t>0&&t<1)breaks[n++]=t;}
    }
    std::sort(breaks,breaks+n);
    for(unsigned interval=1;interval<n;++interval){
        const float lo=breaks[interval-1],hi=breaks[interval];if(hi-lo<1e-8f)continue;
        const float middle=(lo+hi)*.5f;float a=0,bq=0,c=-radius*radius;
        for(int axis=0;axis<3;++axis){
            const float p=Component(from,axis),v=Component(velocity,axis),x=p+middle*v;
            const float low=Component(b.center,axis)-Component(b.half,axis),high=Component(b.center,axis)+Component(b.half,axis);
            float base=0,slope=0;if(x<low){base=p-low;slope=v;}else if(x>high){base=p-high;slope=v;}
            a+=slope*slope;bq+=2*base*slope;c+=base*base;
        }
        float t=lo;const float atLo=(a*lo+bq)*lo+c;
        if(atLo>1e-8f){
            if(a<1e-12f)continue;const float discriminant=bq*bq-4*a*c;if(discriminant<0)continue;
            t=(-bq-std::sqrt((std::max)(0.f,discriminant)))/(2*a);
            if(t<lo-1e-6f||t>hi+1e-6f)continue;t=(std::max)(lo,(std::min)(hi,t));
        }
        auto out=At(b,Add(from,Scale(velocity,t)),radius);
        if(!out.touching)continue;
        out.swept=true;out.fraction=t;return out;
    }
    return At(b,to,radius);
}
}

// Read-only geometry query, also usable by the presentation pass. Coordinates
// are metres in the weapon gfx-local frame; supplied boxes must use that frame.
inline Contact Sweep(const Shape& shape,Vec3 from,Vec3 to,float radius=PalmRadius){
    Contact best;
    if(!detail::Valid(shape)||!detail::Finite(from)||!detail::Finite(to)||!std::isfinite(radius)||radius<=0||radius>.10f)return best;
    bool initial=false;
    for(unsigned i=0;i<shape.count;++i){
        auto hit=detail::BoxSweep(shape.boxes[i],from,to,radius);
        if(!hit.touching)continue;
        const bool overlap=!hit.swept;
        if(!best.touching || (overlap && !initial) || (overlap==initial && (overlap?detail::Length(Subtract(hit.point,to))>detail::Length(Subtract(best.point,to)):hit.fraction<best.fraction))){best=hit;initial=overlap;}
    }
    if(best.touching){
        best.correction=Subtract(best.point,to);const float distance=detail::Length(best.correction);
        if(distance>MaxCorrection)best.correction=Scale(best.correction,MaxCorrection/distance);
    }
    return best;
}

struct Sample {
    std::uintptr_t owner=0;
    std::uint64_t sequence=0,generation=0,leftGeneration=0,rightGeneration=0,nowMs=0;
    bool allowed=false,jammed=false,tracked=false,grip=false,supportHeld=false;
    Vec3 palm{};          // Raw support palm in weapon-local metres.
    Vec3 handRelative{};  // Raw left-minus-right hand, in stable tracking axes/metres.
    Vec3 handTravel{};    // Raw support hand minus tracked head, in the same stable axes/metres.
    Vec3 headPosition{};  // Raw tracked head position in stable LOCAL metres.
    Vec3 weaponForward{0,0,-1}; // Raw tracked weapon hand direction, not native recoil.
    Vec3 weaponUp{0,1,0}; // A second axis preserves twisting about the barrel.
    Shape shape{};
};
struct Output { bool active=false,tap=false,shake=false;Contact contact{}; };
class State {
    Sample previous{};
    bool have=false,armed=false,shakeHeld=false,shakeOut=false,linearOut=false,shakeUsesUp=false;
    Vec3 shakeReference{},upReference{},shakePeak{},shakeAxis{},linearReference{},linearPeak{},linearAxis{};
    float angularOutSpeed=0,angularReturnSpeed=0,linearOutSpeed=0,linearReturnSpeed=0;
    std::uint64_t lastAction=0,shakeStarted=0;
    void StopShake(){shakeHeld=shakeOut=linearOut=false;shakeStarted=0;angularOutSpeed=angularReturnSpeed=linearOutSpeed=linearReturnSpeed=0;}
    void Remember(const Sample& in){previous=in;have=true;}
    Output Start(const Sample& in){
        Clear();Remember(in);Output out;out.active=true;out.contact=Sweep(in.shape,in.palm,in.palm);
        armed=!Sweep(in.shape,in.palm,in.palm,PalmRadius+.020f).touching;
        return out;
    }
public:
    void Clear(){*this={};}
    Output Step(const Sample& in){
        Vec3 direction,up;
        const bool good=in.owner&&in.sequence&&in.allowed&&in.jammed&&in.tracked
            && (in.supportHeld||(detail::Valid(in.shape)&&detail::Finite(in.palm)&&detail::Length(in.palm)<3.5f))
            && detail::Finite(in.handRelative)&&detail::Finite(in.handTravel)&&detail::Finite(in.headPosition)
            && detail::Length(in.handRelative)<2.5f&&detail::Length(in.handTravel)<2.5f
            && detail::Unit(in.weaponForward,direction)&&detail::Unit(in.weaponUp,up);
        if(!good){Clear();return {};}
        const bool changed=!have||in.owner!=previous.owner||in.generation!=previous.generation
            ||in.leftGeneration!=previous.leftGeneration||in.rightGeneration!=previous.rightGeneration||in.supportHeld!=previous.supportHeld;
        if(changed)return Start(in);
        if(in.sequence==previous.sequence){Output out;out.active=true;out.contact=Sweep(in.shape,in.palm,in.palm);return out;}
        if(in.sequence<previous.sequence||in.nowMs<=previous.nowMs||in.nowMs-previous.nowMs>100)return Start(in);
        const float dt=float(in.nowMs-previous.nowMs)*.001f;
        const Vec3 step=Subtract(in.palm,previous.palm);
        const float relativeMove=detail::Length(Subtract(in.handRelative,previous.handRelative));
        const float ownMove=detail::Length(Subtract(in.handTravel,previous.handTravel));
        const float maxStep=(std::min)(.20f,.035f+3.f*dt);
        // Held shakes use the controller pair directly. A graphics/contact
        // calibration jump must not repeatedly erase their motion history.
        if((!in.supportHeld&&detail::Length(step)>maxStep) || relativeMove>maxStep || ownMove>maxStep
            ||detail::Length(Subtract(in.headPosition,previous.headPosition))>maxStep)return Start(in);
        Output out;out.active=true;out.contact=Sweep(in.shape,previous.palm,in.palm);
        const bool ready=!lastAction || in.nowMs-lastAction>=220;
        const bool outside=!Sweep(in.shape,in.palm,in.palm,PalmRadius+.020f).touching;
        // Attribution requires support-hand motion as well as relative contact.
        // Native recoil or moving the gun into a still support hand is not a tap.
        if(!in.supportHeld && armed && ready && out.contact.touching && out.contact.swept
            && -DotProduct(step,out.contact.normal)/dt>=.25f
            && relativeMove/dt>=.20f && ownMove/dt>=.18f){
            out.tap=true;lastAction=in.nowMs;armed=false;StopShake();
        } else if(out.contact.touching) armed=false;
        else if(outside && ready) armed=true;

        // A gripped support palm must stay at the weapon. Require a deliberate
        // excursion and reversal, using both raw hand axes so roll is visible.
        // Measure speed over the stroke, not precisely at its turning point.
        const bool nearWeapon=in.supportHeld||Sweep(in.shape,in.palm,in.palm,PalmRadius+.025f).touching;
        const Vec3 weaponTravel=Subtract(in.handTravel,in.handRelative);
        if(!in.grip||!nearWeapon||out.tap)StopShake();
        else if(!shakeHeld){shakeHeld=true;shakeReference=direction;upReference=up;linearReference=weaponTravel;shakeStarted=0;}
        else {
            Vec3 priorDirection,priorUp;detail::Unit(previous.weaponForward,priorDirection);detail::Unit(previous.weaponUp,priorUp);
            auto angle=[](Vec3 a,Vec3 b){return std::atan2(detail::Length(detail::Cross(a,b)),DotProduct(a,b));};
            const float forwardSpeed=angle(priorDirection,direction)/dt,upSpeed=angle(priorUp,up)/dt;
            if(shakeStarted && in.nowMs-shakeStarted>900){StopShake();}
            else if(!shakeOut){
                const float forwardAngle=angle(shakeReference,direction),upAngle=angle(upReference,up);
                const bool useUp=upAngle>forwardAngle;const auto current=useUp?up:direction;
                const Vec3 cross=detail::Cross(useUp?upReference:shakeReference,current);const float n=detail::Length(cross);
                angularOutSpeed=(std::max)(angularOutSpeed,(std::max)(forwardSpeed,upSpeed));
                const float excursion=(std::max)(forwardAngle,upAngle);
                if(!shakeStarted && excursion>.04f)shakeStarted=in.nowMs;
                if(excursion>=.2094395f && angularOutSpeed>=.8f && n>.01f){
                    shakeOut=true;shakeUsesUp=useUp;shakePeak=current;shakeAxis=Scale(cross,1/n);angularReturnSpeed=0;
                }
            } else {
                const Vec3 current=shakeUsesUp?up:direction;
                const float returned=std::atan2(-DotProduct(detail::Cross(shakePeak,current),shakeAxis),DotProduct(shakePeak,current));
                if(returned<0){shakePeak=current;angularReturnSpeed=0;}
                else angularReturnSpeed=(std::max)(angularReturnSpeed,shakeUsesUp?upSpeed:forwardSpeed);
                if(returned>=.1745329f && angularReturnSpeed>=.8f && ready)out.shake=true;
            }
            // Straight forward/back shakes also work. Head-relative travel
            // excludes walking/room-scale motion; raw travel of both hands
            // prevents a head-only nod from impersonating a two-hand shake.
            if(shakeHeld&&!out.shake) {
                const Vec3 travelStep=Subtract(weaponTravel,Subtract(previous.handTravel,previous.handRelative));
                const Vec3 headStep=Subtract(in.headPosition,previous.headPosition);
                const float travelSpeed=detail::Length(travelStep)/dt;
                const float bothSpeed=(std::min)(detail::Length(Add(travelStep,headStep)),
                    detail::Length(Add(Subtract(in.handTravel,previous.handTravel),headStep)))/dt;
                if(!linearOut) {
                    const Vec3 excursion=Subtract(weaponTravel,linearReference);const float distance=detail::Length(excursion);
                    linearOutSpeed=(std::max)(linearOutSpeed,(std::min)(travelSpeed,bothSpeed));
                    if(!shakeStarted&&distance>.010f)shakeStarted=in.nowMs;
                    if(distance>=.035f&&linearOutSpeed>=.25f){linearOut=true;linearPeak=weaponTravel;linearAxis=Scale(excursion,1/distance);linearReturnSpeed=0;}
                } else {
                    const float returned=DotProduct(Subtract(linearPeak,weaponTravel),linearAxis);
                    if(returned<0){linearPeak=weaponTravel;linearReturnSpeed=0;}
                    else linearReturnSpeed=(std::max)(linearReturnSpeed,(std::min)(travelSpeed,bothSpeed));
                    if(returned>=.025f&&linearReturnSpeed>=.25f&&ready)out.shake=true;
                }
            }
            if(out.shake){lastAction=in.nowMs;StopShake();}
        }
        Remember(in);return out;
    }
};
} // namespace fc2vr::unjam
