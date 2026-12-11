#pragma once
#include "pose_frame.h"
#include <algorithm>
#include <cmath>

namespace fc2vr::drone {
using tracking::Vec3;
using tracking::GameBasis;
using tracking::PoseFrame;
using tracking::Add;
using tracking::Subtract;
using tracking::Scale;
using tracking::DotProduct;
inline bool Finite(Vec3 v) { return std::isfinite(v.x)&&std::isfinite(v.y)&&std::isfinite(v.z); }
inline float Axis(float x) {
    if(!std::isfinite(x))return 0;
    const float a=std::fabs(x);
    return a<=.18f?0:std::copysign(std::min(1.f,(a-.18f)/.82f),x);
}
inline float Trigger(float x) { return std::isfinite(x)?std::clamp((x-.10f)/.90f,0.f,1.f):0.f; }
inline Vec3 Unit(Vec3 v,Vec3 fallback) {
    const float n=DotProduct(v,v);
    return Finite(v)&&n>1e-8f?Scale(v,1.f/std::sqrt(n)):fallback;
}
struct Input {float x=0,y=0,yaw=0,pitch=0,up=0,down=0,faster=0,slower=0;};
struct Config {float speed=3,minSpeed=.25f,maxSpeed=30,turnDegrees=75;};
class Motion {
    GameBasis start{},basis{};
    tracking::ReferenceFrame reference{};
    Vec3 eye{},previousHead{};
    float worldScale=1,yaw=0,pitch=0,speed=3;
    Config config{};
    uint64_t last=0;
    bool have=false;
public:
    bool Enter(const PoseFrame& frame,Vec3 head,uint64_t now,Config cfg={}) {
        if(!Finite(head)||!Finite(frame.game.P)||!Finite(frame.game.F)||!Finite(frame.game.R)||!Finite(frame.game.U)
            ||!std::isfinite(frame.worldScale)||frame.worldScale<=0)return false;
        config=cfg;
        if(!std::isfinite(config.minSpeed)||config.minSpeed<=0)config.minSpeed=.25f;
        if(!std::isfinite(config.maxSpeed)||config.maxSpeed<config.minSpeed)config.maxSpeed=(std::max)(30.f,config.minSpeed);
        if(!std::isfinite(config.speed))config.speed=3;
        if(!std::isfinite(config.turnDegrees))config.turnDegrees=75;
        config.turnDegrees=std::clamp(config.turnDegrees,10.f,180.f);
        speed=std::clamp(config.speed,config.minSpeed,config.maxSpeed);
        start=basis=frame.game;reference=frame.reference;worldScale=frame.worldScale;
        eye=frame.WorldPosition(head);previousHead=frame.ReferencePosition(head);
        yaw=pitch=0;last=now;have=Finite(eye);return have;
    }
    void Leave() {have=false;last=0;}
    bool Active() const {return have;}
    float Speed() const {return speed;}
    Vec3 Eye() const {return eye;}
    void Apply(PoseFrame& frame,Vec3 head,Vec3 headForward,uint64_t now,bool tracked,const Input& input,bool fresh) {
        if(!have)return;
        const float dt=now>=last?float(now-last)*.001f:0;last=now;
        const auto headRef=Scale(reference.Position(head),worldScale);
        if(tracked&&Finite(headRef)) {
            eye=Add(eye,basis.Direction(Subtract(headRef,previousHead)));
            previousHead=headRef;
        }
        if(tracked&&fresh&&dt>0&&dt<=.1f) {
            const float rate=config.turnDegrees*.0174532925199433f;
            yaw=std::remainder(yaw+Axis(input.yaw)*rate*dt,6.283185307179586f);
            pitch=std::clamp(pitch+Axis(input.pitch)*rate*dt,-1.3962634f,1.3962634f);
            const float cy=std::cos(yaw),sy=std::sin(yaw),cp=std::cos(pitch),sp=std::sin(pitch);
            const auto forward=Add(Scale(start.F,cy),Scale(start.R,sy));
            basis.R=Add(Scale(start.R,cy),Scale(start.F,-sy));
            basis.F=Add(Scale(forward,cp),Scale(start.U,sp));
            basis.U=Add(Scale(start.U,cp),Scale(forward,-sp));
            speed=std::clamp(speed*std::exp2((Trigger(input.faster)-Trigger(input.slower))*1.5f*dt),config.minSpeed,config.maxSpeed);
            const auto forwardView=Unit(basis.Direction(reference.Direction(headForward)),basis.F);
            const auto right=Unit(Vec3{forwardView.y,-forwardView.x,0},basis.R);
            auto velocity=Add(Add(Scale(forwardView,Axis(input.y)),Scale(right,Axis(input.x))),
                Vec3{0,0,Trigger(input.up)-Trigger(input.down)});
            const float n=DotProduct(velocity,velocity);
            if(n>1)velocity=Scale(velocity,1.f/std::sqrt(n));
            const auto next=Add(eye,Scale(velocity,speed*worldScale*dt));
            if(Finite(next)&&std::fabs(next.x)<100000&&std::fabs(next.y)<100000&&std::fabs(next.z)<100000)eye=next;
        }
        frame.reference=reference;frame.worldScale=worldScale;
        frame.game=basis;
        // Rotate around the currently tracked eyes, retaining stereo/IPD and
        // physical head movement. Never publish this origin to native gameplay.
        frame.game.P=Subtract(eye,basis.Direction(previousHead));
        frame.bodyAnchor={};frame.comfortActive=false;frame.mountHandoff=false;
    }
};
}
