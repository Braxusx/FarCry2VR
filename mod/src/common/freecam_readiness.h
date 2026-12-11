#pragma once
#include <cstdint>

namespace fc2vr::freecam_entry {
enum Block : uint32_t {
    NoSnapshot=1u<<0,Stale=1u<<1,OwnerChanged=1u<<2,Frame=1u<<3,
    Controls=1u<<4,Vehicle=1u<<5,Gadget=1u<<6,Swimming=1u<<7,
    Climbing=1u<<8,HeldObject=1u<<9,Reload=1u<<10,Ammo=1u<<11,
    Unjam=1u<<12,Repair=1u<<13,Throw=1u<<14,Use=1u<<15,
    Trigger=1u<<16,Updating=1u<<17,Loading=1u<<18
};
struct Snapshot {uint64_t tick=0,epoch=0;uintptr_t pawn=0;uint32_t blockers=NoSnapshot;};
inline uintptr_t CurrentPawn(const Snapshot& sample,uint64_t now,uint64_t epoch) {
    constexpr uint32_t interrupted=Loading|OwnerChanged|Controls|Vehicle|Gadget|Swimming;
    if(!sample.tick || now<sample.tick || now-sample.tick>250 || sample.epoch!=epoch
        || (sample.blockers&interrupted)) return 0;
    return sample.pawn;
}
struct Publication {
    Snapshot sample{};
    uint32_t capturedBusy=0;
    static constexpr uint32_t Actions=Climbing|HeldObject|Reload|Ammo|Unjam|Repair|Throw|Use|Trigger;
    void Publish(Snapshot next,bool captured) {
        const bool same=sample.pawn==next.pawn && sample.epoch==next.epoch;
        if(!captured || !same)capturedBusy=0;
        if(captured) {
            // Input capture clears pending gestures to prevent replay. That
            // cleanup must not make an already-busy entry request become idle.
            if(same && sample.tick && sample.tick<=next.tick && next.tick-sample.tick<=250)
                capturedBusy|=sample.blockers&Actions;
            capturedBusy|=next.blockers&Actions;
            next.blockers|=capturedBusy;
        }
        sample=next;
    }
    void Retire(uint64_t epoch){sample={0,epoch,0,Loading};capturedBusy=0;}
};
struct Status {
    uint32_t blockers=NoSnapshot;
    uint64_t ageMs=UINT64_MAX;
    unsigned gameTicks=0;
    bool ready()const{return blockers==0;}
};
inline Status Evaluate(const Snapshot& sample,uint64_t now,uintptr_t pawn,uint64_t epoch,unsigned ticks) {
    Status result{sample.blockers,UINT64_MAX,ticks};
    if(!sample.tick)result.blockers|=NoSnapshot;
    else {
        if(sample.tick<=now)result.ageMs=now-sample.tick;
        if(result.ageMs>250)result.blockers|=Stale;
        if(!pawn || sample.pawn!=pawn || sample.epoch!=epoch)result.blockers|=OwnerChanged;
    }
    if(ticks)result.blockers|=Updating;
    return result;
}
// Preference/capability flags are deliberately not inputs. Enabling manual
// repair alone never reserves the player's hands or prevents camera entry.
inline bool RepairBusy(bool handsOwned,uint64_t target,bool ownsHolster) {
    return handsOwned || target!=0 || ownsHolster;
}
inline const char* Reason(uint32_t bits) {
    if(bits&Loading)return "loading";
    if(bits&OwnerChanged)return "player changed";
    if(bits&Controls)return "gameplay unavailable";
    if(bits&Vehicle)return "vehicle or mounted gun";
    if(bits&Gadget)return "map, phone or gadget";
    if(bits&Swimming)return "swimming";
    if(bits&Climbing)return "climbing or reaching";
    if(bits&HeldObject)return "holding an object or NPC";
    if(bits&Reload)return "reloading or cycling weapon";
    if(bits&Ammo)return "holding ammunition";
    if(bits&Unjam)return "clearing weapon jam";
    if(bits&Repair)return "repair in progress";
    if(bits&Throw)return "throw in progress";
    if(bits&Use)return "interaction pending";
    if(bits&Trigger)return "release triggers";
    if(bits&Frame)return "tracking pose unavailable";
    if(bits&Updating)return "finishing game update";
    if(bits&(NoSnapshot|Stale))return "waiting for game update";
    return "ready";
}
enum class Decision {Idle,Wait,Enter,Reject};
// The caller retains input capture/transition ownership throughout Wait. A busy
// native action is rejected immediately; only publication/scheduling can retry.
class Pending {
    bool active=false;
    uint64_t since=0,generation=0;
    uintptr_t owner=0;
public:
    void Begin(uint64_t now,uintptr_t pawn,uint64_t space){active=true;since=now;owner=pawn;generation=space;}
    void Cancel(){active=false;}
    bool Active()const{return active;}
    Decision Step(uint64_t now,bool contextAllowed,const Status& state,uintptr_t pawn,uint64_t space) {
        if(!active)return Decision::Idle;
        if(!contextAllowed || !owner || owner!=pawn || generation!=space || now<since || now-since>250){active=false;return Decision::Reject;}
        if(state.ready()){active=false;return Decision::Enter;}
        constexpr uint32_t transient=Updating|NoSnapshot|Stale;
        if(state.blockers&~transient){active=false;return Decision::Reject;}
        return Decision::Wait;
    }
};
}
