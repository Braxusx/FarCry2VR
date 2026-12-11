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
// Lateral travel follows the carriage on a rail and swings the muzzle in
// the opposite direction on a tripod. Wrist pointing keeps its direction.
inline float HandleYaw(float wrist,float lateral,float forward,bool twoHands,bool rail) {
    const float travel=rail ? lateral : -lateral;
    if(twoHands)return YawMotion(wrist,travel,forward,true);
    return Wrap(wrist)+std::atan2(travel,std::max(.10f,.46f-forward));
}
// The rail's handles use lift as well as wrist tilt. A pivot follows wrist
// tilt alone so vertical reach does not add a second pitch command.
inline float HandlePitch(float wristDelta,float lift,bool both,bool rail,bool inverted) {
    const float pitch=rail ? 1.35f*wristDelta+(both?.85f:.55f)*std::atan2(lift,.40f) : wristDelta;
    return (inverted?-1.f:1.f)*pitch;
}

// The compact Rover rail reaches high elevation with less physical reach
// than the truck. Blend lift and wrist at lower gain, bounded to its arc.
inline float RoverHandlePitch(float wristDelta,float lift,bool both,bool inverted) {
    const float pitch=.64f*wristDelta+(both?.37f:.24f)*std::atan2(lift,.48f);
    return (inverted?-1.f:1.f)*std::clamp(pitch,-.88f,.88f);
}
inline bool AimSampleInterrupted(double previous,double current) {
    return previous>0 && (!std::isfinite(current) || current<previous || current-previous>.10);
}

struct ShotCue { float left=0,right=0; };
inline ShotCue ShotHaptics(float strength,bool leftGripping,bool rightActive) {
    if(!std::isfinite(strength) || strength<=0) return {};
    return {leftGripping?std::min(.34f*strength,1.f):0.f,
            rightActive?std::min(.62f*strength,1.f):0.f};
}

// Keep native axis limits and clear the pad's dead zone without oscillating
// across the target. At a mechanical stop, rebase before reversing.
class AimResponse {
    float target=0;
    double last=0;
    int sign=0;
    double probeSince=0;
    float probeBarrel=0,stopHand=0,offset=0;
    int probeSign=0,stopSign=0;
    bool vertical=false;
    float Delta(float value) const {return vertical?value:Wrap(value);}
public:
    explicit AimResponse(bool pitch=false):vertical(pitch) {}
    void Reset(){*this=AimResponse(vertical);}
    float Update(float desired,float barrel,double seconds,bool roverPitch=false) {
        if(!std::isfinite(desired) || !std::isfinite(barrel) || !std::isfinite(seconds)) {Reset();return 0;}
        const auto dt=seconds-last;
        if(stopSign) {
            const float travel=Delta(desired-stopHand)*float(stopSign);
            if(travel>=0) stopHand=desired;
            if(travel>=-.009f) {last=seconds;target=barrel;return 0;}
            // Rebase at the furthest reached angle. Reversing now pulls away
            // from the native stop without crossing the overshot hand travel.
            offset=Delta(stopHand-barrel);stopSign=0;
        }
        const float reachable=Delta(desired-offset);
        if(!last || dt<0 || dt>.10) {target=reachable;sign=probeSign=0;}
        else target=Delta(target+Delta(reachable-target)*float(-std::expm1(-dt/.016)));
        last=seconds;
        const float error=Delta(target-barrel)*57.2957795f;
        const int direction=error<0?-1:1;
        if(std::fabs(error)<3.f) probeSign=0;
        else if(direction!=probeSign || std::fabs(Delta(barrel-probeBarrel))>.004f) {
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
        const float ramp=roverPitch?8.f:4.18f;
        const float range=roverPitch?.32f:.58f;
        return float(direction)*(.42f+range*std::clamp((std::fabs(error)-.32f)/ramp,0.f,1.f));
    }
};

// Deliberate stick input owns the axis until release. Re-anchor the tracked
// grip on the first sample after release to prevent spring-back.
class GripAim {
    AimResponse response{};
    bool stickTurn=false,vertical=false;
public:
    explicit GripAim(bool pitch=false):response(pitch),vertical(pitch) {}
    void Reset() {response.Reset();stickTurn=false;}
    float WithoutCamera(float stick) {
        if(std::fabs(stick)<=.4f) return 0;
        stickTurn=true;
        return stick;
    }
    float Axis(float stick,float motion,float camera,double seconds,float& origin,bool roverPitch=false) {
        const bool turning=std::fabs(stick)>.4f;
        const float polarity=vertical?1.f:-1.f;
        if(turning || stickTurn) {
            origin=camera-polarity*motion;
            if(!vertical) origin=Wrap(origin);
            response.Reset();
            stickTurn=turning;
            return turning?stick:0;
        }
        const float desired=origin+polarity*motion;
        return polarity*response.Update(desired,camera,seconds,vertical && roverPitch);
    }
};
}
