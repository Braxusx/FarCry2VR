#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace fc2vr::pistol {
enum class Magazine { Installed, Pouch, Hand };
class ChargingTriggerRoute {
    bool down=true,consumed=false;
    void* owner=nullptr;
public:
    bool WantsTarget(float value) const { return !down && value>.6f; }
    bool Update(float value,void* target) {
        const bool pressed=value>(down?.35f:.6f);
        if(!pressed) {owner=nullptr;consumed=false;}
        else if(!down) {owner=target;consumed=target!=nullptr;}
        down=pressed;
        return consumed;
    }
    void* Owner() const { return owner; }
    void Retire() { owner=nullptr; }
};
struct Input {
    bool allowed=false,tracked=false,reload=false,grip=false,chest=false,well=false,slide=false;
    float relativeBack=0,stroke=.065f,rackThreshold=.04f;
    int clip=0,reserve=0;
    uint64_t generation=0,leftGeneration=0,rightGeneration=0;
    float boltLift=0;
    bool rightTrigger=false;
    bool chargeWithTrigger=false,chargeTrigger=false;
};
struct Output {bool eject=false,pickup=false,insert=false,racked=false,slidePulled=false;};
struct BoltCycle {
    enum class Phase { Lift, Back, Forward, Close };
    Phase phase=Phase::Lift;
    float startLift=0,turn=0;
    bool waitForTrigger=false;

    void Move(const Input& in,float back,float& pull,Output& out) {
        constexpr float liftTravel=.036f;
        const float lift=std::clamp((in.boltLift-startLift)/liftTravel,0.f,1.f);
        const float travel=std::clamp(back,0.f,in.stroke);
        switch(phase) {
        case Phase::Lift:
            turn=lift;
            if(lift>=1)phase=Phase::Back;
            break;
        case Phase::Back:
            pull=travel;
            if(pull>=in.rackThreshold){phase=Phase::Forward;out.slidePulled=true;}
            break;
        case Phase::Forward:
            pull=travel;
            if(pull<=.018f)phase=Phase::Close;
            break;
        case Phase::Close:
            pull=travel;
            turn=lift;
            if(pull>.025f){phase=Phase::Forward;turn=1;}
            else if(turn<=.33f){out.racked=true;waitForTrigger=in.rightTrigger;}
            break;
        }
    }
    void Cancel(){phase=Phase::Lift;turn=0;}
};
struct State {
    Magazine magazine=Magazine::Installed;
    bool chamber=false,down=true,racking=false,rear=false;
    bool chargeDown=true,chargeWithTrigger=false;
    float startBack=0,pull=0;
    uint64_t generation=0,leftGeneration=0,rightGeneration=0;
    BoltCycle bolt;
    bool boltAction=false,spent=false;
    void Init(int clip,bool manualBolt=false){*this={};chamber=clip>0;boltAction=manualBolt;}
    bool CanFire(int clip)const{return chamber && clip>0 && !bolt.waitForTrigger;}
    bool CanRack(int clip)const{return magazine==Magazine::Installed && !chamber && (clip>0 || (boltAction && (spent || racking)));}
    float SlideRest(bool pistol)const{return pistol && !chamber?.035f:0.f;}
    float VisualTravel(bool pistol,float stroke)const {
        const float rest=SlideRest(pistol);
        return racking?rest+(stroke-rest)*std::clamp(pull/stroke,0.f,1.f):rest;
    }
    void Shot(int clip){spent=boltAction;chamber=!boltAction && magazine==Magazine::Installed && clip>0;}
    void CancelCharge(){racking=rear=false;pull=0;bolt.Cancel();}
    void CancelGesture(){if(magazine==Magazine::Hand)magazine=Magazine::Pouch;down=chargeDown=true;CancelCharge();}
    Output Step(const Input& in) {
        Output out;
        if(in.clip<=0)chamber=false;
        if(generation!=in.generation || leftGeneration!=in.leftGeneration || rightGeneration!=in.rightGeneration) {
            CancelGesture();generation=in.generation;leftGeneration=in.leftGeneration;rightGeneration=in.rightGeneration;
        }
        if(!in.allowed || !in.tracked || !std::isfinite(in.relativeBack) || (boltAction&&!std::isfinite(in.boltLift))) {CancelGesture();return out;}
        if(!in.rightTrigger)bolt.waitForTrigger=false;
        const bool press=in.grip&&!down,release=!in.grip&&down;down=in.grip;
        if(in.chargeWithTrigger!=chargeWithTrigger) {
            chargeWithTrigger=in.chargeWithTrigger;chargeDown=true;CancelCharge();
        }
        const bool chargeHeld=chargeWithTrigger?in.chargeTrigger:in.grip;
        const bool chargePress=chargeHeld&&!chargeDown,chargeRelease=!chargeHeld&&chargeDown;
        chargeDown=chargeHeld;
        if(in.reload && magazine==Magazine::Installed) {
            magazine=Magazine::Pouch;racking=rear=false;pull=0;bolt.Cancel();out.eject=true;return out;
        }
        if(magazine==Magazine::Pouch && press && in.chest && (in.reserve>0 || in.clip>0)) {
            magazine=Magazine::Hand;out.pickup=true;return out;
        }
        if(magazine==Magazine::Hand) {
            if(in.grip && in.well)out.insert=true;
            else if(release)magazine=Magazine::Pouch;
            return out;
        }
        if(CanRack(in.clip)) {
            if(chargePress && in.slide){racking=true;rear=false;startBack=in.relativeBack;pull=0;bolt.startLift=in.boltLift;}
            if(boltAction && racking) {
                if(chargeHeld)bolt.Move(in,in.relativeBack-startBack,pull,out);
                if(out.slidePulled)spent=false;
                if(out.racked || chargeRelease){chamber=out.racked&&in.clip>0;CancelCharge();}
                return out;
            }
            if(racking && chargeHeld){pull=std::clamp(in.relativeBack-startBack,0.f,in.stroke);if(pull>=in.rackThreshold){out.slidePulled=!rear;rear=true;}}
            if(racking && chargeRelease){out.racked=rear;chamber=rear;CancelCharge();}
        } else CancelCharge();
        return out;
    }
    void Inserted(int clip) {magazine=Magazine::Installed;if(clip<=0)chamber=false;down=true;}
};
// Exactly one native reserve debit followed by the native clip setter. Ammo
// already in the old magazine stays in native inventory (normal tactical-reload
// accounting); the chamber gate above prevents firing those rounds while out.
template<class Debit,class Set>
bool InsertAmmo(int clip,int missing,Debit debit,Set set,int& result) {
    result=clip;if(clip<0 || clip>100 || missing<0 || missing>100 || clip+missing>100)return false;
    const int transferred=missing?debit(missing):0;
    if(transferred<0 || transferred>missing)return false;
    result=clip+transferred;if(result<=0)return false;
    if(transferred)set(result);
    return true;
}
inline bool MapLiftFinished(bool seen,double now,double started,bool normal,bool map,bool phone) {
    return (seen || now-started>8.0) && normal && !map && !phone;
}
}
