#pragma once
#include <cmath>
#include <cstdint>

namespace fc2vr::deck {
// A2SM06 moves the boat as a rigid sequence. The engine trigger shares
// its translation and heading even after the trigger becomes unusable.
struct Pose {
    double x=0,y=0,z=0,rightX=0,rightY=0;
    uint64_t epoch=0,tick=0;
    bool renderOnly=false;
    bool Visible() const { return tick || renderOnly; }
};
struct Observation {
    Pose view{};
    bool nearMotor=false;
    Pose Walking() const { return nearMotor ? view : Pose{}; }
    Observation At(uint64_t epoch,uint64_t now) const {
        if(!view.tick || epoch!=view.epoch || now-view.tick>=350) return {};
        if(now-view.tick<100) return *this;
        // A missed publication can last longer than the motion budget.
        // Keep contrast and cull policy only. Never reuse a stale transform.
        Observation area{};
        area.view.epoch=epoch;
        area.view.renderOnly=true;
        return area;
    }
};

inline Observation FromTrigger(const float* m,const float* feet,uint64_t epoch,uint64_t tick) {
    const float dx=feet[0]-m[12],dy=feet[1]-m[13];
    if(!(std::fabs(feet[2]-m[14])<.65f &&
         std::fabs(m[0]*m[0]+m[1]*m[1]-1)<.02f && m[0]*m[5]-m[1]*m[4]>.98f)) return {};
    const double length=std::hypot(double(m[0]),double(m[1]));
    const Pose pose{m[12],m[13],m[14],m[0]/length,m[1]/length,epoch,tick};
    const bool motor=dx*dx+dy*dy<64;
    // Crossing the 8 m walking radius toward the gun used to drop the
    // render bounds and contrast shader mid-fight. Extend only those
    // effects along the deck, in the rotating trigger's local coordinates.
    const double across=dx*pose.rightX+dy*pose.rightY;
    const double along=dy*pose.rightX-dx*pose.rightY;
    // The hatch is off centre. The port crate path reaches about -5.6 m
    // across at two separate stops. Keep the other rail and ends unchanged.
    if(!motor && !(across>-6.f && across<4.5 && along>0 && along<24)) return {};
    return {pose,motor};
}

// A single missing sample during a step must not permanently disarm
// the deck reader. Retry briefly without publishing a stale transform.
struct Watch {
    uint64_t epoch=0,lastSeen=0;
    bool Continue(const Observation& now,uint64_t currentEpoch,uint64_t tick) {
        if(now.view.tick) {
            epoch=now.view.epoch;lastSeen=now.view.tick;
            return true;
        }
        return lastSeen && epoch==currentEpoch && tick-lastSeen<350;
    }
};

// Row-vector convention. Keep the world-to-deck subtraction in double
// precision at the mission's ~3 km world coordinates. Reproject the same
// deck-local point through the previous boat transform and previous eye.
inline bool Reproject(Pose cur,Pose prev,const double* inverse,const double* priorVP,
                      float* toDeck,float* toPrevious) {
    if(!cur.tick || !prev.tick || cur.epoch!=prev.epoch || cur.tick<=prev.tick ||
        cur.tick-prev.tick>100) return false;
    const auto dx=cur.x-prev.x,dy=cur.y-prev.y,dz=cur.z-prev.z;
    const double step=dx*dx+dy*dy+dz*dz;
    if(!(step>1e-8 && step<.45*.45 && cur.rightX*prev.rightX+cur.rightY*prev.rightY>.998)) return false;
    for(int r=0;r<4;++r) {
        const double* v=inverse+r*4;
        const double x=v[0]-v[3]*cur.x,y=v[1]-v[3]*cur.y,z=v[2]-v[3]*cur.z;
        const double a=x*cur.rightX+y*cur.rightY,b=y*cur.rightX-x*cur.rightY;
        float* local=toDeck+r*4;
        local[0]=float(a);local[1]=float(b);local[2]=float(z);local[3]=float(v[3]);
        const double u=prev.rightX*a-prev.rightY*b+prev.x*v[3];
        const double w=prev.rightY*a+prev.rightX*b+prev.y*v[3];
        const double h=z+prev.z*v[3];
        for(int j=0;j<4;++j)
            toPrevious[r*4+j]=float(u*priorVP[j]+w*priorVP[4+j]+h*priorVP[8+j]+v[3]*priorVP[12+j]);
    }
    return true;
}
} // namespace fc2vr::deck
