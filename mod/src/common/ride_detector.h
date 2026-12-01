#pragma once
#include "tracking_frame.h"
#include <cmath>
#include <cstdint>
namespace fc2vr::tracking {
// Passive rides use the default action map in the intro. Detect small coherent
// entity motion without stick input, then retain the seat through traffic stops.
class RideDetector {
    bool have=false, active=false, passenger=false;
    std::uintptr_t skeleton=0,graphics=0;
    Vec3 previous{},start{},lastTravel{},passengerStart{};
    double last=0,window=0,blockedUntil=0;
    float seatedHeight=0;
    void Restart(double now,Vec3 pos) {start=passengerStart=pos;window=now;lastTravel={};}
public:
    bool PassengerControls() const {return passenger;}
    bool Update(double now,Vec3 pos,std::uintptr_t skel,std::uintptr_t gfx,bool valid,
                bool stick,bool explicitVehicle,bool blocked,float height) {
        if (!valid || blocked || !skel || !gfx || !std::isfinite(now) || !std::isfinite(height)
            || !std::isfinite(pos.x) || !std::isfinite(pos.y) || !std::isfinite(pos.z)) { *this={}; return false; }
        if (!have || skel!=skeleton || gfx!=graphics) {
            *this={}; have=true; skeleton=skel; graphics=gfx; previous=pos; last=now; Restart(now,pos);
            active=passenger=explicitVehicle; seatedHeight=height; return active;
        }
        const double dt=(now-last)*.001; last=now;
        const float dx=pos.x-previous.x,dy=pos.y-previous.y; previous=pos;
        if (explicitVehicle) { active=passenger=true; seatedHeight=height; Restart(now,pos); return true; }
        if (stick) { active=passenger=false; Restart(now,pos); blockedUntil=now+300; return false; }
        if (active && height>seatedHeight+.25f) { // standing up / leaving this seat
            active=passenger=false; Restart(now,pos); blockedUntil=now+300; return false;
        }
        // This height is taken from FC2's native camera bone and skeleton root.
        // Recorded taxi seats are 1.38 m high; the standing Pala rig is 1.67 m.
        const bool seatedPosture=height>0 && height<=1.52f;
        if(!seatedPosture) { passenger=false; passengerStart=pos; }
        if (dt<=0 || dt>.25) { Restart(now,pos); return active; }
        if (dx*dx+dy*dy>static_cast<float>(3600*dt*dt)) {
            active=passenger=false; Restart(now,pos); blockedUntil=now+150; return false;
        }
        if (active && passenger) return true; // a confirmed seat survives traffic stops
        if (now<blockedUntil) { Restart(now,pos); return false; }
        const float x=pos.x-start.x,y=pos.y-start.y;
        const float distance2=x*x+y*y;
        const float prior2=lastTravel.x*lastTravel.x+lastTravel.y*lastTravel.y;
        // The camera can follow the first few millimetres immediately. Taking
        // away on-foot input needs sustained travel: a pawn settling against
        // a wall or tree can make the same initial movement with empty hands.
        if(now-window<100) return active || prior2>0 || (now-window>=10 && distance2>=.004f*.004f);
        const bool moved=distance2>=.018f*.018f;
        const float along=x*lastTravel.x+y*lastTravel.y;
        const bool coherent=moved && along>0 && along*along>=.25f*distance2*prior2;
        if(coherent) {
            if(!active) { active=true; seatedHeight=height; }
            // A stationary player squeezed against a Pala wall can slide over
            // 0.4 m. Only sustained displacement in a seated posture owns hands.
            const float tx=pos.x-passengerStart.x,ty=pos.y-passengerStart.y;
            if(seatedPosture && tx*tx+ty*ty>=.60f*.60f) passenger=true;
        } else if(!moved || prior2>0) {
            passengerStart=pos;
        }
        lastTravel=moved?Vec3{x,y,0}:Vec3{};
        start=pos; window=now;
        return active || moved;
    }
};
} // namespace fc2vr::tracking
