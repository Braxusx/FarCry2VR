#pragma once
#include "pose_frame.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace fc2vr::damage {
using tracking::Vec3;
constexpr unsigned DurationMs=650;
struct Bearing { float right{},forward{},life{}; };
struct Frame {
    float confirmation{};
    std::array<Bearing,4> bearings{};
};
inline float Life(std::uint64_t now,std::uint64_t hit) {
    if(!hit || now<hit || now-hit>=DurationMs) return 0;
    const float remaining=1.f-float(now-hit)/DurationMs;
    return remaining*(2.f-remaining);
}
struct History {
    struct Hit {Vec3 direction{}; std::uint64_t time{};};
    std::array<Hit,4> hits{};
    std::uint64_t last{};
    void Confirm(std::uint64_t now) {last=now;}
    void From(Vec3 delta,std::uint64_t now) {
        Confirm(now);
        const float length=std::hypot(delta.x,delta.y);
        if(!std::isfinite(length) || length<.10f) return;
        const Vec3 unit{delta.x/length,delta.y/length,0};
        Hit* slot=&hits.front();
        for(auto& h:hits) {
            if(Life(now,h.time)>0 && tracking::DotProduct(h.direction,unit)>.94f) {slot=&h;break;}
            if(h.time<slot->time) slot=&h;
        }
        *slot={unit,now};
    }
    Frame View(std::uint64_t now,Vec3 forward,Vec3 right) const {
        Frame out{};
        out.confirmation=Life(now,last);
        if(!out.confirmation) return out;
        float length=std::hypot(forward.x,forward.y);
        if(length<.05f) {
            forward={-right.y,right.x,0};
            length=std::hypot(forward.x,forward.y);
        }
        if(!(length>.001f)) return out;
        forward={forward.x/length,forward.y/length,0};
        right={forward.y,-forward.x,0};
        for(size_t i=0;i<hits.size();++i) {
            out.bearings[i]={tracking::DotProduct(hits[i].direction,right),
                tracking::DotProduct(hits[i].direction,forward),Life(now,hits[i].time)};
        }
        return out;
    }
};

// Vertices are tangents of visual angles around the common headset forward.
// Both eyes project the same feathered shape using their real optical centres.
template<class Triangle>
void Triangles(const Frame& frame,Triangle triangle) {
    if(frame.confirmation<=0) return;
    struct Vertex {float x,y,alpha;};
    const auto band=[&](float angle,float half,int steps,float inner,float peak,float alpha,bool lobe) {
        const auto edge=[&](int step) {
            const float t=float(step)/steps,a=angle+(2.f*t-1.f)*half;
            const float x=std::cos(a),y=std::sin(a);
            const float side=std::min(1.f,3.f*std::min(t,1.f-t));
            const float opacity=lobe?alpha*side*side*(3-2*side):alpha;
            const auto at=[&](float radius,float weight) {return Vertex{x*radius,y*radius,opacity*weight};};
            // Keep the colour continuous out to the asymmetric corners of either eye.
            // The intermediate rings also keep the angular feather smooth across the field.
            return std::array<Vertex,7>{{at(inner,0),at(inner+.25f*(peak-inner),.15f),
                at(inner+.65f*(peak-inner),.72f),at(peak,1),at(1.35f,1),at(2.2f,1),at(8.f,1)}};
        };
        auto previous=edge(0);
        for(int i=1;i<=steps;++i) {
            const auto next=edge(i);
            for(size_t j=0;j+1<next.size();++j) {
                triangle(previous[j],next[j],next[j+1]);
                triangle(previous[j],next[j+1],previous[j+1]);
            }
            previous=next;
        }
    };
    band(0,3.14159265f,32,.67f,1.12f,.22f*frame.confirmation,false);
    for(const auto& b:frame.bearings) {
        if(b.life<=0) continue;
        const float a=std::atan2(b.forward,b.right),alpha=.70f*b.life;
        if(std::fabs(b.forward)>1.1f*std::fabs(b.right)) {
            band(a-.55f,.46f,10,.40f,.87f,alpha,true);
            band(a+.55f,.46f,10,.40f,.87f,alpha,true);
        } else band(a,.69f,12,.40f,.87f,alpha,true);
    }
}
}
