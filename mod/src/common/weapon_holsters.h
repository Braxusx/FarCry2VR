#pragma once
#include <cmath>
#include <cstdint>

namespace fc2vr::holsters {
enum Zone { None, RightShoulder, Hip, LeftHip, LeftShoulder, Chest };
// Native pad slots: primary, secondary, special, machete. No inventory copies.
inline int Slot(Zone zone) {
    switch(zone) { case RightShoulder:return 0;case Hip:return 1;
        case LeftShoulder:return 2;case LeftHip:case Chest:return 3;default:return -1; }
}
struct Point { float right,up,forward; };
inline float Score(Point p,Point center,Point radius,float scale) {
    const float x=(p.right-center.right)/(radius.right*scale);
    const float y=(p.up-center.up)/(radius.up*scale);
    const float z=(p.forward-center.forward)/(radius.forward*scale);
    return x*x+y*y+z*z;
}
inline Zone Reach(Point p,float scale,float hipDepth,Zone previous=None) {
    if(!std::isfinite(p.right)||!std::isfinite(p.up)||!std::isfinite(p.forward)
        ||!std::isfinite(scale)||!std::isfinite(hipDepth)) return None;
    scale=scale<.75f?.75f:scale>1.5f?1.5f:scale;
    hipDepth=hipDepth<.45f?.45f:hipDepth>.95f?.95f:hipDepth;
    const float scores[]={100.f,
        Score(p,{.20f,-.12f,-.06f},{.24f,.23f,.27f},scale),
        Score(p,{.24f,-hipDepth,.02f},{.24f,.30f,.28f},scale),
        Score(p,{-.24f,-hipDepth,.02f},{.24f,.30f,.28f},scale),
        Score(p,{-.20f,-.12f,-.06f},{.24f,.23f,.27f},scale)};
    // Permit the top/front of the shoulder. The front boundary slopes back
    // below the collar, leaving the pecs clear regardless of reach scale.
    auto allowed=[&](int zone) {
        if(zone==Hip || zone==LeftHip) return p.up<=-hipDepth+.20f+(previous==Zone(zone)?.025f:0.f);
        if(zone!=RightShoulder && zone!=LeftShoulder) return true;
        const bool exiting=previous==Zone(zone);
        const float collar=p.up>=-.20f?.12f:.12f+(p.up+.20f)*3.f;
        const float front=collar<-.06f?-.06f:collar;
        return p.forward<=front+(exiting?.015f:0.f) && p.up>=(exiting?-.31f:-.29f);
    };
    Zone nearest=None;float best=1.f;
    for(int i=1;i<=4;++i) if(allowed(i) && scores[i]<best) {best=scores[i];nearest=Zone(i);}
    // 20% wider exit radius and nearest-zone arbitration avoid edge chatter.
    if(previous>=RightShoulder && previous<=LeftShoulder && allowed(previous) && scores[previous]<1.44f
        && (nearest==None || scores[previous]<=best+.20f)) return previous;
    return nearest;
}

// Native grenade input must wait for the owner to lift the inventory lock.
// Keep a short tap until that acknowledgement, emit one native press, then
// leave the native throw strategy time to launch. Its ComputeThrowParams hook
// acknowledges entry into Launch, allowing a short post-launch settling time.
// Repeated polling/held input cannot enqueue multiple throws or extend a timeout.
struct ThrowAccess {
    bool down=false,pending=false,sent=false;
    uint64_t deadline=0,pulseUntil=0,finishUntil=0;
    void Reset(){*this={};}
    bool Step(uint64_t now,bool requested,bool locked,bool allowed,bool computed=false) {
        if(!allowed){Reset();return false;}
        const bool wasPending=pending;
        if(requested && !down){pending=true;sent=false;deadline=now+1200;}
        down=requested;
        if(pending && now>=deadline)pending=false;
        if(pending && !locked){pending=false;sent=true;pulseUntil=wasPending?now+120:now;finishUntil=now+3000;}
        if(sent && computed && now+250<finishUntil)finishUntil=now+250;
        const bool emit=sent && now<finishUntil && (requested || now<pulseUntil) && !locked;
        if(sent && now>=finishUntil){sent=false;pulseUntil=finishUntil=0;}
        return emit;
    }
    uint64_t Until() const {return pending?deadline:sent?finishUntil:0;}
};
enum class Intent : int { Disabled=-2, Suspended=-1, Away=0, Held=1 };
// A loaded pawn has no retained grip. The shoreline can likewise issue a
// deferred native draw after the swim flag clears. Protect either handoff
// until the player takes a weapon or the native transition has settled.
struct DrawGuard {
    static constexpr uint64_t HandoffMs=4000;
    bool loaded=false;
    uint64_t until=0;
    void Load() { *this={true,0}; }
    void Arm(uint64_t deadline) { *this={false,deadline}; }
    void BeginPlayable(uint64_t now) {
        if(loaded) {loaded=false;until=now+HandoffMs;}
    }
    // Sticky grip reuses the ordinary manual holster. Claim it once at a
    // native handoff so a subsequent deliberate selection releases it normally.
    bool TakeStickyReturn(uint64_t now,bool deliberate) {
        BeginPlayable(now);
        const bool take=now<until && !deliberate;
        until=0;
        return take;
    }
    bool Protect(uint64_t now,Intent intent,bool retainedGrip) {
        BeginPlayable(now);
        if(intent==Intent::Disabled || intent==Intent::Held || retainedGrip) until=0;
        return now<until;
    }
};
// A new deliberate return is a new epoch, not a hostile native redraw. The
// first visible weapon belongs to the put-away animation we are about to ask for.
enum class ReturnAction { Wait, Post, Yield };
struct ReturnRequests {
    bool seen=false,wasOut=false,seenAway=false,posted=false;
    unsigned tries=0,redraws=0;
    double lastPost=0,redraw[4]{};
    void Reset() { *this={}; }
    ReturnAction Step(double now,bool out,bool mayYield) {
        if(!std::isfinite(now)) return ReturnAction::Wait;
        if(seen && out && !wasOut && seenAway) {
            redraw[redraws++%4]=now;
            if(mayYield && redraws>=4 && now-redraw[redraws%4]<10) return ReturnAction::Yield;
        }
        seen=true;wasOut=out;
        if(!out) {seenAway=true;tries=0;posted=false;return ReturnAction::Wait;}
        if(tries>=4 || (posted && now-lastPost<1.2)) return ReturnAction::Wait;
        posted=true;lastPost=now;++tries;return ReturnAction::Post;
    }
};
struct Hold {
    bool armed=false,holding=false,down=true;
    Intent intent=Intent::Disabled;
    void Cancel() { armed=holding=false;down=true;intent=Intent::Suspended; }
    void Suspend() { intent=Intent::Suspended; }
    bool Update(bool enabled,bool allowed,bool current,float squeeze,bool resumeHeld=false) {
        const bool wasHolding=holding;
        if(!enabled) { Cancel();intent=Intent::Disabled;return false; }
        if(!allowed) { Cancel();return false; }
        if(!current || !std::isfinite(squeeze)) {
            if(resumeHeld&&holding)Suspend();else Cancel();
            return false;
        }
        down=squeeze>(down?.35f:.6f);
        if(!armed) {
            if(down) {intent=Intent::Suspended;return false;}
            armed=true;
        }
        if(!down) holding=false;
        intent=holding?Intent::Held:Intent::Away;
        return wasHolding && !holding;
    }
    bool Select() {
        if(!armed || !down) return false;
        holding=true;intent=Intent::Held;return true;
    }
};
// The native owner uses only current input. A missing sample never means release.
inline Intent Current(Intent intent,uint64_t published,uint64_t now,bool current) {
    return intent==Intent::Disabled?intent:
        (!current || !published || now<published || now-published>200)?Intent::Suspended:intent;
}
}
