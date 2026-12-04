#pragma once
#include <algorithm>
#include <cmath>

namespace fc2vr::turret {
inline bool KeepGrip(bool enabled,bool tracked,float squeeze) {
    return enabled && tracked && std::isfinite(squeeze) && squeeze>=.4f;
}
inline float Wrap(float angle) {return std::remainder(angle,6.283185307f);}
// The rear handles swing around a pivot ahead of the hands. Both the lateral
// and fore-aft travel contribute to the angle as the player walks the arc.
inline float YawMotion(float wristDelta,float lateral,float forwardTravel,bool twoHands) {
    if(!twoHands) return Wrap(wristDelta);
    const float arc=std::atan2(lateral,std::max(.10f,.46f-forwardTravel));
    const float wristWeight=.65f-.45f*std::min(std::fabs(lateral)/.18f,1.f);
    return arc+wristWeight*Wrap(wristDelta);
}
// Sliding a rear grip to the right points the muzzle to the left. Wrist
// pointing and stick aiming keep their conventional direction.
inline float RearHandleYaw(float wrist,float lateral,float forward,bool twoHands) {
    if(twoHands)return YawMotion(wrist,-lateral,forward,true);
    return Wrap(wrist)-std::atan2(lateral,std::max(.10f,.46f-forward));
}
// Use the same native look-axis dead-zone compensation as normal turn speed.
// The old 0.28 base remained inside Dunia's ~0.4 dead zone until the hand was
// over a degree ahead of the barrel. Preserve the native traverse speed/limits
// and native stops. Use a tighter correction for the slow horizontal traverse.
inline float Drive(float errorDegrees,float fullInputDegrees=8.f) {
    if(!std::isfinite(errorDegrees) || std::fabs(errorDegrees)<.15f) return 0;
    return std::copysign(std::min(1.f,.42f+.58f*std::fabs(errorDegrees)/fullInputDegrees),errorDegrees);
}

class YawResponse {
    float target=0;
    double last=0;
    int sign=0;
    double probeSince=0;
    float probeBarrel=0,stopHand=0,offset=0;
    int probeSign=0,stopSign=0;
public:
    void Reset(){*this={};}
    float Update(float desired,float barrel,double seconds) {
        if(!std::isfinite(desired) || !std::isfinite(barrel) || !std::isfinite(seconds)) {Reset();return 0;}
        const auto dt=seconds-last;
        if(stopSign) {
            const float travel=Wrap(desired-stopHand)*float(stopSign);
            if(travel>=0) stopHand=desired;
            if(travel>=-.009f) {last=seconds;target=barrel;return 0;}
            // Rebase at the furthest reached angle. Reversing now pulls away
            // from the native stop without crossing the overshot hand travel.
            offset=Wrap(stopHand-barrel);stopSign=0;
        }
        const float reachable=Wrap(desired-offset);
        if(!last || dt<0 || dt>.10) {target=reachable;sign=probeSign=0;}
        else target=Wrap(target+Wrap(reachable-target)*float(-std::expm1(-dt/.016)));
        last=seconds;
        const float error=Wrap(target-barrel)*57.2957795f;
        const int direction=error<0?-1:1;
        if(std::fabs(error)<3.f) probeSign=0;
        else if(direction!=probeSign || std::fabs(Wrap(barrel-probeBarrel))>.004f) {
            probeSince=seconds;probeBarrel=barrel;probeSign=direction;
        } else if(seconds-probeSince>=.13) {
            stopSign=direction;stopHand=desired;sign=probeSign=0;target=barrel;
            return 0;
        }
        // A native pad step already clears the .4 dead zone. Make the last
        // fraction of a degree settle before asking for a step in reverse.
        const float threshold=direction==sign?.32f:.62f;
        if(std::fabs(error)<threshold) {sign=0;return 0;}
        sign=direction;
        return float(direction)*(.42f+.58f*std::clamp((std::fabs(error)-.32f)/4.18f,0.f,1.f));
    }
};

// A deliberate stick turn transfers yaw to the game's pad controls. Re-anchor
// the hand on the first tracked sample after release so it can carry on there.
class GripYaw {
    YawResponse response{};
    bool stickTurn=false;
public:
    void Reset() {*this={};}
    float WithoutCamera(float stick) {
        if(std::fabs(stick)<=.4f) return 0;
        stickTurn=true;
        return stick;
    }
    float Axis(float stick,float motion,float camera,double seconds,float& origin) {
        const bool turning=std::fabs(stick)>.4f;
        if(turning || stickTurn) {
            origin=Wrap(camera+motion);
            response.Reset();
            stickTurn=turning;
            return turning?stick:0;
        }
        return -response.Update(origin-motion,camera,seconds);
    }
};
}
