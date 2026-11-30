#pragma once
#include <cstdint>

namespace fc2vr::shotgun {
// Native clip remains the total live ammunition in the weapon. A fired hull
// is no longer part of that count, but still requires an extraction stroke.
enum class Chamber { Empty, Live, Spent };
enum class Shell { Pouch, Hand };
inline bool ValidClip(int clip) { return clip>=0 && clip<=100; }
struct Input {
    bool allowed=false,tracked=false,grip=false,pouch=false,port=false,actionClosed=false;
    int clip=0,reserve=0,missing=0;
    uint64_t sequence=0,generation=0,leftGeneration=0,rightGeneration=0;
};
struct Output { bool pickup=false,insert=false,returned=false; };
struct State {
    Chamber chamber=Chamber::Empty;
    Shell shell=Shell::Pouch;
    bool down=true,open=false,portArmed=false,haveSequence=false;
    uint64_t sequence=0,generation=0,leftGeneration=0,rightGeneration=0;

    void Init(int clip) { *this={};AutomaticCycle(clip); }
    void AutomaticCycle(int clip) {
        open=false;chamber=ValidClip(clip)&&clip>0?Chamber::Live:Chamber::Empty;
    }
    bool CanFire(int clip) const { return ValidClip(clip)&&clip>0&&!open&&chamber==Chamber::Live; }
    void Shot(int after) {
        // Call only after the native observer confirms a successful shot.
        if(ValidClip(after)) { chamber=Chamber::Spent;open=false; }
    }
    bool Rear(int clip) {
        if(open) return false;
        const bool ejectLive=ValidClip(clip)&&clip>0&&chamber==Chamber::Live;
        chamber=Chamber::Empty;open=true;
        return ejectLive; // Adapter removes exactly one native live round.
    }
    bool Front(int clip) {
        if(!open) return false; // A short stroke cannot create a chamber round.
        open=false;chamber=ValidClip(clip)&&clip>0?Chamber::Live:Chamber::Empty;
        return chamber==Chamber::Live;
    }
    void CancelGesture() {
        shell=Shell::Pouch;down=true;portArmed=false;
        // The physical action/chamber survives a holster or tracking pause.
    }
    Output Step(const Input& in) {
        Output out;
        const bool contextChanged=generation!=in.generation || leftGeneration!=in.leftGeneration
            || rightGeneration!=in.rightGeneration;
        if(contextChanged) {
            out.returned=shell==Shell::Hand;CancelGesture();haveSequence=false;
            generation=in.generation;leftGeneration=in.leftGeneration;rightGeneration=in.rightGeneration;
        }
        if(!in.allowed || !in.tracked || !in.sequence || !ValidClip(in.clip)
            || in.reserve<0 || in.missing<0 || in.missing>100 || in.clip+in.missing>100) {
            out.returned=out.returned||shell==Shell::Hand;CancelGesture();return out;
        }
        if(haveSequence&&in.sequence<=sequence) return out;
        haveSequence=true;sequence=in.sequence;
        if(in.clip==0 && chamber==Chamber::Live) chamber=Chamber::Empty;
        const bool press=in.grip&&!down,release=!in.grip&&down;down=in.grip;
        if(shell==Shell::Pouch) {
            if(press && in.pouch && in.reserve>0) {
                shell=Shell::Hand;portArmed=!in.port;out.pickup=true;
            }
            return out;
        }
        if(release) {shell=Shell::Pouch;portArmed=false;out.returned=true;return out;}
        if(!in.port) portArmed=true;
        if(in.grip && in.port && portArmed && in.actionClosed && !open && in.missing>0 && in.reserve>0) {
            out.insert=true;portArmed=false;
        }
        return out;
    }
    void Inserted(int clip) {
        if(!ValidClip(clip)||clip<=0||shell!=Shell::Hand) return;
        shell=Shell::Pouch;down=true;portArmed=false;
        // Topping up cannot cycle the action or replace a spent chamber hull.
    }
};

// The native debit owns reserve arithmetic; the adapter rechecks current native
// owner, reserve and capacity immediately before this transaction. Never write
// a guessed capacity or add a round after a rejected/partial native debit.
template<class Debit,class Set>
bool InsertAmmo(int clip,int missing,int reserve,Debit debit,Set set,int& result) {
    result=clip;
    if(!ValidClip(clip) || missing<=0 || missing>100 || clip+missing>100 || reserve<=0) return false;
    if(debit(1)!=1) return false;
    result=clip+1;set(result);return true;
}
} // namespace fc2vr::shotgun
