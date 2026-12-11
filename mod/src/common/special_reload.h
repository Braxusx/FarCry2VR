#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include "pose_authority.h"

namespace fc2vr::special_reload {
enum class Kind : std::uint8_t {None,Spas,Dart,Pkm,M249,Mgl,Mortar,Flare,Flame,Crossbow};
enum class Grip : std::uint8_t {Free,Action,Ammo,OldBox,Belt};
enum class Stage : std::uint8_t {Idle,Opened,Seated,Charge,BeltReady};

inline bool HasAction(Kind kind) {
    return kind==Kind::Dart || kind==Kind::Pkm || kind==Kind::M249
        || kind==Kind::Mgl || kind==Kind::Flare;
}
inline bool BeltFed(Kind kind) {return kind==Kind::Pkm || kind==Kind::M249;}
inline bool Bulk(Kind kind) {return BeltFed(kind) || kind==Kind::Flame;}

struct Input {
    bool eligible=false,grip=false,action=false,pouch=false;
    int clip=0,missing=0,reserve=0,slot=-1;
    float motion=0;
    std::uint64_t sequence=0;
    bool continuingPumpGrip=false;
    std::uint64_t now=0;
    bool boxContact=false,boxClear=false,beltContact=false,beltAtTray=false;
};
struct Result {
    bool pickup=false,actionGrab=false,opened=false,closed=false,racked=false;
    bool boxGrab=false,boxRemoved=false,beltLaid=false;
    bool pumpRear=false;
    int transfer=0,seat=-1;
};
// One native input press for a round actually transferred by a tracked drop.
// The game can sample input several times while the seating animation plays.
struct MortarDrop {
    authority::Stamp source{};
    std::uint64_t room=0,pressAt=0;
    bool Current(const authority::Stamp& current) const {
        return authority::SameContext(source,current,1) && source.handGeneration[0]==current.handGeneration[0]
            && source.publicationGaps==current.publicationGaps;
    }
    bool Press(const authority::Stamp& current,std::uint64_t now,bool ready) {
        if(!Current(current)) {*this={};return false;}
        if(pressAt && (!ready || now-pressAt>=100)) {*this={};return false;}
        if(!ready) return false;
        if(!pressAt) pressAt=now;
        return true;
    }
};
struct Cycle {
    Grip grip=Grip::Free;
    Stage stage=Stage::Idle;
    unsigned staged=0;
    std::uint64_t sequence=0;
    std::uint64_t gripUntil=0,swingStarted=0;
    bool down=true,atStop=false,armed=false,emptyCharge=false;
    bool boxRemoved=false,mortarGripUsed=false;
    float fraction=0,start=0;

    bool CanFire() const {return stage==Stage::Idle && grip!=Grip::Action && !swingStarted;}
    bool Closing() const {return stage==Stage::Opened || stage==Stage::Seated || stage==Stage::BeltReady;}
    bool CanTakeAmmo(Kind kind,int missing,int reserve) const {
        if(grip!=Grip::Free || swingStarted || missing<=0 || reserve<=0)return false;
        if(BeltFed(kind))return stage==Stage::Opened && boxRemoved;
        if(kind==Kind::Spas || kind==Kind::Mortar || kind==Kind::Flame || kind==Kind::Crossbow)
            return stage==Stage::Idle || (kind==Kind::Spas && stage==Stage::Charge);
        return stage==Stage::Opened || (kind==Kind::Mgl && stage==Stage::Seated);
    }
    bool CanGrabAction(Kind kind,int clip,int missing,int reserve) const {
        if(grip==Grip::Ammo || swingStarted)return false;
        if(kind==Kind::Spas)return stage==Stage::Charge;
        if(!HasAction(kind))return false;
        if(Closing())return !BeltFed(kind) || stage!=Stage::Seated;
        // The rotating magazine's native remaining-round order is owned
        // by the game. Begin individual chamber loading from an empty drum.
        return missing>0 && reserve>0 && (kind!=Kind::Mgl || clip==0);
    }
    void Suspend() {
        grip=Grip::Free;down=true;atStop=armed=false;
        gripUntil=swingStarted=0;
        fraction=Closing()?1.f:0.f;
    }
    void Cancel() {
        if(stage!=Stage::Charge)stage=Stage::Idle;
        staged=0;
        boxRemoved=mortarGripUsed=false;
        Suspend();
    }
    void StartSwing(std::uint64_t now) {
        if(grip==Grip::Free && !swingStarted)swingStarted=now;
    }
    void FinishAction(Kind kind,const Input& in,Result& out) {
        const bool closing=Closing();
        fraction=closing?0.f:1.f;
        if(closing) {
            if(staged && (!BeltFed(kind) || stage==Stage::BeltReady))out.transfer=Bulk(kind)?in.missing:
                std::min(in.missing,kind==Kind::Mgl?int(CountSlots()):1);
            staged=0;boxRemoved=false;stage=Stage::Idle;out.closed=true;
        } else {stage=Stage::Opened;out.opened=true;}
    }
    void AwaitPump() {stage=Stage::Charge;}
    void CancelCharge() {
        if(stage!=Stage::Charge)return;
        stage=Stage::Idle;emptyCharge=false;
        if(grip==Grip::Action)grip=Grip::Free;
        fraction=0;atStop=false;
    }
    Result Step(Kind kind,const Input& in) {
        Result out;
        if(!in.eligible || !std::isfinite(in.motion)) {Suspend();return out;}
        if(!in.sequence || in.sequence<=sequence)return out;
        sequence=in.sequence;
        const bool press=in.grip&&!down,release=!in.grip&&down;
        down=in.grip;
        if(release)gripUntil=0;
        if(!in.grip)mortarGripUsed=false;
        if(grip==Grip::OldBox) {
            if(in.boxClear && in.grip && !boxRemoved){boxRemoved=true;out.boxRemoved=true;}
            if(release)grip=Grip::Free;
            return out;
        }
        if(grip==Grip::Belt) {
            if(in.beltAtTray && in.grip && stage==Stage::Seated){stage=Stage::BeltReady;out.beltLaid=true;}
            if(release)grip=Grip::Free;
            return out;
        }
        if(swingStarted) {
            constexpr float duration=145.f;
            const float t=std::clamp(float(in.now-swingStarted)/duration,0.f,1.f);
            const float swing=t*t*(3.f-2.f*t);
            fraction=Closing()?1.f-swing:swing;
            if(t>=1.f) {swingStarted=0;FinishAction(kind,in,out);}
            return out;
        }
        if(press && kind!=Kind::Spas && in.now)gripUntil=in.now+155;
        if(grip==Grip::Free && in.grip) {
            const bool actionPress=press || (gripUntil && in.now<=gripUntil)
                || (kind==Kind::Spas && in.continuingPumpGrip);
            if(BeltFed(kind) && actionPress && stage==Stage::Opened && !boxRemoved && in.boxContact) {
                grip=Grip::OldBox;gripUntil=0;out.boxGrab=true;
            } else if(BeltFed(kind) && actionPress && stage==Stage::Seated && in.beltContact) {
                grip=Grip::Belt;gripUntil=0;
            } else if(actionPress && in.action && CanGrabAction(kind,in.clip,in.missing,in.reserve)) {
                gripUntil=0;
                grip=Grip::Action;atStop=false;start=in.motion;out.actionGrab=true;
            } else if(in.pouch && (press || (kind==Kind::Crossbow && actionPress) || (kind==Kind::Mortar && !mortarGripUsed))
                && CanTakeAmmo(kind,in.missing,in.reserve)) {
                mortarGripUsed=kind==Kind::Mortar;
                gripUntil=0;
                grip=Grip::Ammo;armed=in.slot<0;out.pickup=true;
            }
            return out;
        }
        if(grip==Grip::Action) {
            if(release) {
                grip=Grip::Free;
                fraction=Closing()?1.f:0.f;
                return out;
            }
            if(kind==Kind::Spas) {
                fraction=std::clamp(in.motion-start,0.f,1.f);
                if(!atStop && fraction>=.88f) {atStop=true;out.pumpRear=true;}
                if(atStop && fraction<=.12f) {CancelCharge();out.racked=true;}
                return out;
            }
            if(atStop)return out;
            const bool closing=Closing();
            fraction=std::clamp((closing?1.f:0.f)+in.motion-start,0.f,1.f);
            if(closing?fraction>.12f:fraction<.88f)return out;
            atStop=true;
            FinishAction(kind,in,out);
            return out;
        }
        if(grip!=Grip::Ammo)return out;
        if(in.slot<0)armed=true;
        const bool seated=armed && in.slot>=0 && in.slot<4
            && !(staged&(1u<<in.slot)) && in.missing>int(CountSlots()) && in.reserve>int(CountSlots());
        if(seated && (kind==Kind::Mortar?release:in.grip)) {
            grip=Grip::Free;armed=false;out.seat=in.slot;
            if(HasAction(kind)) {staged|=1u<<in.slot;stage=Stage::Seated;}
            else {
                out.transfer=Bulk(kind)?in.missing:1;
                if(kind==Kind::Spas && in.clip==0) {AwaitPump();emptyCharge=true;}
            }
        } else if(release) {grip=Grip::Free;armed=false;}
        return out;
    }
    unsigned CountSlots() const {
        unsigned count=0;
        for(unsigned bits=staged;bits;bits>>=1)count+=bits&1u;
        return count;
    }
};

template<class Debit,class Set>
int Transfer(int clip,int capacity,int reserve,int requested,Debit debit,Set set) {
    if(clip<0 || capacity<=0 || capacity>1000 || clip>capacity || reserve<=0 || requested<=0)return 0;
    const int limit=std::min({capacity-clip,reserve,requested});
    if(!limit)return 0;
    const int accepted=debit(limit);
    if(accepted<=0 || accepted>limit)return 0;
    set(clip+accepted);
    return accepted;
}
}
