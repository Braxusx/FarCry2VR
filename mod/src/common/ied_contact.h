#pragma once
#include "pose_frame.h"
#include "interaction_view.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

namespace fc2vr::ied_contact {
using tracking::Vec3;
struct Contact {
    uint64_t target=UINT64_MAX; // terrain can have a collision shape without an entity
    Vec3 point{},normal{};
    bool hit=false;
};

// The forward ray allows a deliberate short reach. Other directions cover the
// thickness of a charge pressed sideways or down. Probe only on the trigger.
template<class Raycast>
Contact Find(const interaction::Ray& hand,Vec3 modelOrigin,Raycast raycast,const Vec3* head=nullptr) {
    using namespace tracking;
    Contact best;
    if(!hand.valid) return best;
    float nearest=std::numeric_limits<float>::infinity();
    const Vec3 offset=Subtract(modelOrigin,hand.origin);
    const Vec3 axes[]={hand.direction,{1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1}};
    const Vec3 origins[]={hand.origin,modelOrigin};
    const float modelDistance=DotProduct(offset,offset);
    const int count=modelDistance<=.42f*.42f && modelDistance>1e-6f?2:1;
    for(int i=0;i<count;++i) {
        for(int axis=0;axis<7;++axis) {
            const Vec3 direction=axes[axis];
            const Vec3 start=Subtract(origins[i],Scale(direction,.075f));
            auto contact=raycast(start,direction,.075f+(axis==0?.30f:.18f));
            if(!contact.hit) continue;
            const Vec3 delta=Subtract(contact.point,origins[i]),palm=Subtract(contact.point,hand.origin);
            const float distance=DotProduct(delta,delta),length=std::sqrt(DotProduct(contact.normal,contact.normal));
            if(!std::isfinite(distance) || distance>=nearest || DotProduct(palm,palm)>.46f*.46f
                || !std::isfinite(length) || length<.75f || length>1.25f || DotProduct(contact.normal,direction)>-.05f) continue;
            contact.normal=Scale(contact.normal,1.f/length);
            nearest=distance;
            best=contact;
        }
    }
    if(best.hit || !head) return best;

    // A real hand can pass through bark. Rays starting inside a one-sided
    // trunk miss its near face. Trace the player's reach from the outside.
    const Vec3 nearBody{head->x,head->y,hand.origin.z};
    const Vec3 arm=Subtract(hand.origin,nearBody);
    const float length=std::hypot(arm.x,arm.y);
    if(!std::isfinite(length) || length<.03f) return {};
    const Vec3 outward=Scale(arm,1.f/length);
    const float back=std::min(.50f,length);
    const auto start=Subtract(hand.origin,Scale(outward,back));
    auto bark=raycast(start,outward,back+.24f);
    if(!bark.hit) return {};
    const Vec3 delta=Subtract(bark.point,hand.origin);
    const float dist2=DotProduct(delta,delta),n2=DotProduct(bark.normal,bark.normal);
    if(!(dist2<=.46f*.46f && n2>=.75f*.75f && n2<=1.25f*1.25f)) return {};
    bark.normal=Scale(bark.normal,1.f/std::sqrt(n2));
    // Limit the deeper reach to upright surfaces facing the player. Ground
    // and open-air tosses retain their ordinary contact distance.
    if(std::fabs(bark.normal.z)>.70f || DotProduct(bark.normal,outward)>-.20f) return {};
    return bark;
}
inline Vec3 Cross(Vec3 a,Vec3 b) {return {a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x};}

// The four retail charge meshes have their contact face in the local XY
// plane, extending out from Z=0. Keep the grip's twist along that face.
inline bool SurfacePose(float* m,Vec3 point,Vec3 normal) {
    using namespace tracking;
    const float norm=std::sqrt(DotProduct(normal,normal));
    if(!std::isfinite(norm) || norm<.75f || norm>1.25f
        || !std::isfinite(point.x) || !std::isfinite(point.y) || !std::isfinite(point.z)) return false;
    const Vec3 z=Scale(normal,1.f/norm);
    const Vec3 x0{m[0],m[1],m[2]},y0{m[4],m[5],m[6]},z0{m[8],m[9],m[10]};
    const float sx=std::sqrt(DotProduct(x0,x0)),sy=std::sqrt(DotProduct(y0,y0)),sz=std::sqrt(DotProduct(z0,z0));
    if(!(sx>.01f && sy>.01f && sz>.01f) || !std::isfinite(sx+sy+sz)) return false;
    Vec3 x=Cross(y0,z);
    if(DotProduct(x,x)<.01f*sy*sy) x=Subtract(x0,Scale(z,DotProduct(x0,z)));
    const float length=std::sqrt(DotProduct(x,x));
    if(!(length>.0001f)) return false;
    x=Scale(x,1.f/length);
    const Vec3 y=Cross(z,x);
    m[0]=sx*x.x;m[1]=sx*x.y;m[2]=sx*x.z;
    m[4]=sy*y.x;m[5]=sy*y.y;m[6]=sy*y.z;
    m[8]=sz*z.x;m[9]=sz*z.y;m[10]=sz*z.z;
    m[12]=point.x;m[13]=point.y;m[14]=point.z;
    return true;
}
}
