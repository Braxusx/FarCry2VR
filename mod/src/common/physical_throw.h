#pragma once
#include <algorithm>
#include "weapon_holsters.h"
#include "pose_authority.h"
#include "tracking_frame.h"

namespace fc2vr::throwing {
using Vec=tracking::Vec3;
inline bool Finite(Vec p) {return std::isfinite(p.x)&&std::isfinite(p.y)&&std::isfinite(p.z);}
// Apply the existing ThrowScale preference at native handoff. Preserve direction
// and zero-speed drops, and retain the physical throwable's 18 m/s speed cap.
inline Vec AssistedVelocity(Vec velocity,float gain) {
    if(!Finite(velocity))return {};
    gain=std::isfinite(gain)?std::clamp(gain,0.f,3.f):1.3f;
    const float speed=std::sqrt(velocity.x*velocity.x+velocity.y*velocity.y+velocity.z*velocity.z);
    if(speed>0)gain=std::min(gain,18.f/speed);
    return {velocity.x*gain,velocity.y*gain,velocity.z*gain};
}
inline constexpr holsters::Point PouchCenter{-.14f,-.40f,-.01f};
inline bool Pouch(holsters::Point p,bool exit=false) {
    // Tight left-pec reach: entry stops well before the centre of the chest.
    // A small exit margin keeps deliberate grabs/returns stable at the edge.
    return p.up<-.285f && p.up>-.52f
        && holsters::Score(p,PouchCenter,{.085f,.095f,.095f},exit?1.15f:1.f)<1;
}
struct Rotation {float x=0,y=0,z=0,w=1;};
inline bool Finite(Rotation q) {const float n=q.x*q.x+q.y*q.y+q.z*q.z+q.w*q.w;return std::isfinite(n)&&n>.9f&&n<1.1f;}
struct Release {authority::Stamp source{};Vec position{},velocity{};int hand=-1;uint64_t item=0;Vec spin{};};
struct Sample {Vec position{};double time=0;Rotation rotation{};};
struct Input {
    authority::Stamp source{};Vec position[2]{};Rotation rotation[2]{};holsters::Point body[2]{};
    bool allowed=false,tracked[2]{},free[2]{};float squeeze[2]{};uint64_t item=0;
};
struct Inventory {
    uintptr_t item=0;
    int kind=0,count=-1;
    unsigned busyHands=0;
    uint64_t publishedMs=0;

    bool Current(uint64_t observedMs) const {
        return publishedMs && observedMs>=publishedMs && observedMs-publishedMs<200;
    }
};
struct Result {int acquired=-1,returned=-1,rejected=-1;bool released=false;Release launch{};};
struct State {
    int hand=-1;uint64_t item=0,generation=0,handGeneration[2]{},sequence=0;
    bool down[2]{true,true},armed[2]{},hover[2]{};Sample history[16]{};unsigned count=0;
    void Reset(){*this={};}
    Vec Spin() const {
        if(count<2)return {};
        const auto& last=history[count-1];unsigned first=count-1;
        while(first && last.time-history[first-1].time<=.055)--first;
        const float dt=float(last.time-history[first].time);if(dt<.018f || dt>.1f)return {};
        const auto a=history[first].rotation,b=last.rotation;
        if(!Finite(a)||!Finite(b))return {};
        // q_latest * inverse(q_first): angular velocity in XR LOCAL, never
        // inferred from a camera/world transform or from stick turning.
        Rotation d{b.w*-a.x+b.x*a.w+b.y*-a.z-b.z*-a.y,
            b.w*-a.y-b.x*-a.z+b.y*a.w+b.z*-a.x,
            b.w*-a.z+b.x*-a.y-b.y*-a.x+b.z*a.w,
            b.w*a.w+b.x*a.x+b.y*a.y+b.z*a.z};
        if(d.w<0){d.x=-d.x;d.y=-d.y;d.z=-d.z;d.w=-d.w;}
        const float s=std::sqrt(d.x*d.x+d.y*d.y+d.z*d.z);if(s<1e-6f)return {};
        const float speed=std::min(20.f,2.f*std::atan2(s,d.w)/dt),k=speed/s;
        return {d.x*k,d.y*k,d.z*k};
    }
    bool Velocity(Vec& out) const {
        out={};if(count<2)return false;
        const auto& last=history[count-1];unsigned first=count-1;
        while(first && last.time-history[first-1].time<=.085) --first;
        const double dt=last.time-history[first].time;
        if(dt<.018 || dt>.12)return false;
        out={float((last.position.x-history[first].position.x)/dt),float((last.position.y-history[first].position.y)/dt),float((last.position.z-history[first].position.z)/dt)};
        const float speed=std::sqrt(out.x*out.x+out.y*out.y+out.z*out.z);
        if(!Finite(out)||speed>25)return false; // tracking discontinuity, not a super throw
        // Measure tracked motion here; ThrowScale assistance is applied only
        // at native handoff. There is no minimum launch speed.
        const float cap=18.f,scale=speed>cap?cap/speed:1.f;
        out={out.x*scale,out.y*scale,out.z*scale};return true;
    }
    Result Step(const Input& in) {
        Result result;
        if(!in.allowed || !in.source.generation || !in.source.sequence || in.source.predictedTime<=0) {Reset();return result;}
        if(generation!=in.source.generation) {Reset();generation=in.source.generation;}
        if(sequence==in.source.sequence)return result;
        sequence=in.source.sequence;
        bool press[2]{};
        for(int h=0;h<2;++h) {
            if(!in.tracked[h] || !Finite(in.position[h]) || !Finite(in.rotation[h]) || !std::isfinite(in.squeeze[h]) || handGeneration[h]!=in.source.handGeneration[h]) {
                down[h]=true;armed[h]=false;hover[h]=false;
                if(hand==h){hand=-1;item=0;count=0;}
            }
            handGeneration[h]=in.source.handGeneration[h];
            if(!in.tracked[h] || !Finite(in.position[h]) || !Finite(in.rotation[h]) || !std::isfinite(in.squeeze[h]))continue;
            const bool next=in.squeeze[h]>(down[h]?.35f:.6f);
            // Another interaction owns this hand. It cannot arm a future
            // grenade grab while busy, including a shell insertion/release.
            if(!in.free[h]) {down[h]=next;armed[h]=hover[h]=false;continue;}
            if(!next)armed[h]=true;
            press[h]=next&&!down[h]&&armed[h];down[h]=next;
            hover[h]=in.free[h]&&Pouch(in.body[h],hover[h]);
        }
        if(hand>=0) {
            const int h=hand;
            if(item!=in.item || !in.free[h]) {hand=-1;item=0;count=0;return result;}
            const double seconds=double(in.source.predictedTime)*1e-9;
            // A gap invalidates the velocity samples. The same tracked hand can
            // still hold the same item, and a release now has to earn fresh velocity.
            if(count && (seconds<=history[count-1].time || seconds-history[count-1].time>.1))
                count=0;
            if(count==16){for(unsigned i=1;i<16;++i)history[i-1]=history[i];--count;}
            history[count++]={in.position[h],seconds,in.rotation[h]};
            if(!down[h]) {
                if(Pouch(in.body[h],true)) result.returned=h;
                else {
                    Vec v{};
                    if(Velocity(v)){result.released=true;result.launch={in.source,in.position[h],v,h,item,Spin()};}
                    else result.rejected=h;
                }
                hand=-1;item=0;count=0;
            }
            return result;
        }
        for(int h=0;h<2;++h)if(press[h]&&hover[h]) {
            if(!in.item){result.rejected=h;break;}
            hand=h;item=in.item;count=1;history[0]={in.position[h],double(in.source.predictedTime)*1e-9,in.rotation[h]};result.acquired=h;break;
        }
        return result;
    }
};
}
