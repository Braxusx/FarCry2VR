#pragma once
#include "pose_frame.h"
#include "room_scale.h"
#include <cmath>
#include <cstdint>

namespace fc2vr::climb_surface {
using tracking::Vec3;

struct Hit {
    Vec3 point{}, normal{};
    std::uint32_t key=0;
    bool valid=false;
};

inline bool CanSupport(Vec3 normal,float contactZ,float feetZ) {
    const float n2=tracking::DotProduct(normal,normal);
    if(!(n2>=.75f*.75f && n2<=1.25f*1.25f)) return false;
    // The floor under the player's feet is not a handhold. Raised shelves,
    // sloping rock and the underside of an overhang can all support a hand.
    return normal.z<.65f*std::sqrt(n2) || contactZ>feetZ+.12f;
}

inline bool CanMantle(float pullDown,float handHeight,float eyeHeight,float belowHead) {
    // Grabbing a waist-high rock must establish a hold before stepping onto it.
    return pullDown>=.10f && handHeight<eyeHeight-belowHead;
}

// These modes place the character directly. Use the same horizontal sliding
// rule as room-scale walking, and protect the feet and head on vertical pulls.
template<class Cast>
Vec3 LimitPull(Vec3 feet,Vec3 step,float height,float radius,Cast&& cast) {
    using namespace tracking;
    const float horizontal=std::hypot(step.x,step.y);
    Vec3 move{};
    if(horizontal>=.0005f) {
        move=RoomScaleStep({step.x/horizontal,step.y/horizontal,0},horizontal,radius,
            [&](Vec3 direction,float reach) {
                RoomScaleHit nearest{reach};
                for(float z:{.12f,height*.5f,height-.12f}) {
                    const Vec3 from{feet.x,feet.y,feet.z+z};
                    const auto hit=cast(from,direction,reach);
                    if(!hit.valid) continue;
                    const float d=DotProduct(Subtract(hit.point,from),direction);
                    if(d>=0 && d<nearest.distance) nearest={d,hit.normal};
                }
                return nearest;
            });
    }
    const float travel=std::fabs(step.z);
    if(travel>=.0005f) {
        constexpr float inset=.08f;
        const float sign=step.z>0?1.f:-1.f;
        const Vec3 dir{0,0,sign};
        const auto base=Add(Add(feet,move),{0,0,sign>0?height-inset:inset});
        const float edge=radius*.7f;
        const Vec3 footprint[]={{},{edge,0,0},{-edge,0,0},{0,edge,0},{0,-edge,0}};
        float allowed=travel;
        for(auto offset:footprint) {
            const auto from=Add(base,offset);
            const auto hit=cast(from,dir,allowed+inset);
            if(hit.valid) allowed=std::clamp((hit.point.z-from.z)*sign-inset,0.f,allowed);
            if(allowed==0) break;
        }
        move.z=sign*allowed;
    }
    return move;
}

template<class Cast>
bool MantleClear(Vec3 feet,Vec3 landing,float height,float radius,Cast&& cast) {
    using namespace tracking;
    const float rim=radius*.7f;
    const Vec3 footprint[]={{},{rim,0,0},{-rim,0,0},{0,rim,0},{0,-rim,0}};
    for(auto offset:footprint) {
        auto from=Add(landing,offset);
        if(cast(from,{0,0,1},height).valid) return false;
    }
    // Move up outside the ledge before crossing its lip. A clear landing on
    // the far side of a wall alone is insufficient to permit the transfer.
    const float lift=std::max(0.f,landing.z-feet.z);
    if(LimitPull(feet,{0,0,lift},height,radius,cast).z+.005f<lift) return false;
    feet.z+=lift;
    const Vec3 across{landing.x-feet.x,landing.y-feet.y,0};
    const auto delta=Subtract(across,LimitPull(feet,across,height,radius,cast));
    return DotProduct(delta,delta)<=.005f*.005f;
}

// Cast against retail collision. A projected point on a plane (or the bounds
// of an object) is never itself a hold. The visitor only receives actual hits.
template<class Cast,class Visit>
void Probe(Vec3 palm,Vec3 forward,Vec3 palmSide,const Vec3* head,float reach,
           Cast&& cast,Visit&& visit) {
    using namespace tracking;
    if(!(reach>0) || !std::isfinite(reach)) return;
    const float reach2=reach*reach;
    auto distance2=[&](Vec3 point) { const auto d=Subtract(point,palm); return DotProduct(d,d); };
    auto visitNearby=[&](const Hit& hit) {
        return hit.valid && distance2(hit.point)<=reach2 && visit(hit);
    };
    auto through=[&](Vec3 direction) {
        const float n2=DotProduct(direction,direction);
        if(!(n2>.5f && n2<1.5f)) return false;
        direction=Scale(direction,1.f/std::sqrt(n2));
        // A diagonal face can be within the spherical hand reach while its
        // intersection along a world axis is farther away by up to sqrt(3).
        const float span=1.733f*reach+.005f;
        const auto hit=cast(Subtract(palm,Scale(direction,reach+.01f)),direction,reach+.01f+span);
        if(!hit.valid) return false;
        if(distance2(hit.point)<=reach2) return visitNearby(hit);
        const float len=std::sqrt(DotProduct(hit.normal,hit.normal));
        if(!(len>=.75f && len<=1.25f)) return false;
        const auto normal=Scale(hit.normal,1.f/len);
        const float plane=DotProduct(Subtract(palm,hit.point),normal);
        if(!(std::fabs(plane)<=reach)) return false;
        // Recast along the measured normal. This also checks that the palm
        // faces real metal at a rail or real stone at the edge of a boulder.
        return visitNearby(cast(Add(palm,Scale(normal,reach+.01f)),Scale(normal,-1),2*reach+.02f));
    };
    const Vec3 axes[]={forward,palmSide,{0,0,-1},{1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1}};
    for(auto axis:axes) if(through(axis)) return;

    // A tracked hand can already be inside a one-sided wall when the grip
    // closes. Follow the actual arm from the player's side. Extra tolerance
    // is only for penetration behind an entrance, never for air in front.
    constexpr float padding=.14f;
    for(int i=0;head && i<2;++i) {
        const Vec3 body=i?*head:Vec3{head->x,head->y,palm.z};
        const auto arm=Subtract(palm,body);
        const float length=std::sqrt(DotProduct(arm,arm));
        if(!(length>.08f) || !std::isfinite(length)) continue;
        const auto direction=Scale(arm,1.f/length);
        const float back=std::fmin(length,reach+padding+.02f);
        const auto hit=cast(Subtract(palm,Scale(direction,back)),direction,back+reach);
        if(!hit.valid) continue;
        const float dist2=distance2(hit.point);
        if(dist2<=reach2) { if(visitNearby(hit)) return; continue; }
        const auto offset=Subtract(palm,hit.point);
        if(!(dist2<=(reach+padding)*(reach+padding)) || DotProduct(offset,direction)<=0
            || DotProduct(hit.normal,direction)>-.25f) continue;
        // Reject a second blocking face between the palm and the entrance.
        const float dist=std::sqrt(dist2);
        const auto reverse=cast(palm,Scale(direction,-1),dist+.005f);
        if(reverse.valid && distance2(reverse.point)<(dist-.025f)*(dist-.025f)) continue;
        if(visit(hit)) return;
    }
    // At a post or a thin rail the palm can miss on all three principal
    // axes. Sample their bisectors on the last pass of this grip query.
    constexpr float s=.70710678f;
    constexpr Vec3 diagonals[]={{s,s,0},{s,-s,0},{s,0,s},{s,0,-s},{0,s,s},{0,s,-s}};
    for(auto axis:diagonals) if(through(axis)) return;
}
} // namespace fc2vr::climb_surface
