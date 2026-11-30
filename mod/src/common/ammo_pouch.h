#pragma once
#include "pose_authority.h"
#include "weapon_holsters.h"
#include <algorithm>
#include <cstdio>

namespace fc2vr::ammo_pouch {
using holsters::Point;
inline constexpr Point Default{.14f,-.40f,.02f};
inline bool Finite(Point p) {return std::isfinite(p.right)&&std::isfinite(p.up)&&std::isfinite(p.forward);}
inline bool InBounds(Point p) {
    return Finite(p)&&p.right>=-.55f&&p.right<=.55f&&p.up>=-1.10f&&p.up<=-.20f&&p.forward>=-.20f&&p.forward<=.40f;
}
inline Point Bounded(Point p) {
    if(!Finite(p))return Default;
    return {(std::max)(-.55f,(std::min)(.55f,p.right)),(std::max)(-1.10f,(std::min)(-.20f,p.up)),
        (std::max)(-.20f,(std::min)(.40f,p.forward))};
}
inline bool Near(Point p,Point center) {
    return Finite(p)&&InBounds(center)&&holsters::Score(p,center,{.16f,.14f,.20f},1)<1;
}
inline Point Parse(const char* text) {
    Point p{};char extra=0;
    return text&&std::sscanf(text,"%f %f %f %c",&p.right,&p.up,&p.forward,&extra)==3&&InBounds(p)?p:Default;
}
inline void Format(Point p,char* text,size_t size) {
    p=InBounds(p)?p:Default;
    std::snprintf(text,size,"%.4f %.4f %.4f",p.right,p.up,p.forward);
}
struct Input {
    authority::Stamp source{};
    uint64_t now=0;
    uintptr_t owner=0;
    Point hand{};
    bool allowed=false,tracked=false;
    float grip=0,trigger=0;
};
struct Result {bool unlock=false,save=false,cancel=false,claimed=false;Point position=Default;};
class State {
    enum class Phase {Idle,Pending,Dragging,Blocked};
    Phase phase=Phase::Idle;
    Point saved=Default,position=Default,offset{};
    uintptr_t owner=0;
    authority::Stamp previous{};
    bool haveSource=false,armed=false;
    uint64_t start=0,pending=0;
public:
    Point Position()const{return position;}
    Point Saved()const{return saved;}
    bool Claimed()const{return phase!=Phase::Idle;}
    bool Moving()const{return phase==Phase::Dragging;}
    void Load(Point value) {saved=position=InBounds(value)?value:Default;phase=Phase::Idle;armed=false;haveSource=false;}
    void Cancel() {position=saved;phase=Claimed()?Phase::Blocked:Phase::Idle;armed=false;start=pending=0;owner=0;}
    Result Step(const Input& in) {
        Result out;out.position=position;
        const bool tracking=in.tracked&&Finite(in.hand)&&std::isfinite(in.grip)&&std::isfinite(in.trigger)
            &&authority::Fresh(in.source,in.source,in.now,0);
        const bool fresh=in.allowed&&tracking&&in.owner;
        const bool neutral=in.grip<.35f&&in.trigger<.15f;
        const bool changed=haveSource&&(in.source.generation!=previous.generation
            ||in.source.handGeneration[0]!=previous.handGeneration[0]);
        const bool discontinuity=haveSource&&(in.source.receivedMs<previous.receivedMs
            ||in.source.receivedMs-previous.receivedMs>authority::MaxAgeMs);
        if(!fresh||changed||discontinuity||(owner&&owner!=in.owner)) {
            out.cancel=phase==Phase::Pending||phase==Phase::Dragging;
            Cancel();
            // A neutral hand may release the claim even after the weapon/pouch
            // became unavailable. It cannot rearm a gesture outside its context.
            if(tracking&&neutral)phase=Phase::Idle;
            previous=in.source;haveSource=true;out.claimed=Claimed();out.position=position;return out;
        }
        if(haveSource&&in.source.sequence<=previous.sequence) {out.claimed=Claimed();return out;}
        previous=in.source;haveSource=true;
        if(phase==Phase::Blocked) {
            if(neutral){phase=Phase::Idle;armed=true;}
            out.claimed=Claimed();return out;
        }
        if(phase==Phase::Idle) {
            if(neutral)armed=true;
            // Reserve a partially pressed chord before either gameplay action
            // reaches its activation threshold. A grip by itself remains pickup.
            if(armed&&Near(in.hand,position)&&in.grip>.35f&&in.trigger>.15f) {
                phase=Phase::Pending;owner=in.owner;pending=in.now;start=0;armed=false;
            }
        }
        if(phase==Phase::Pending) {
            if(!Near(in.hand,saved)||in.grip<.35f||in.trigger<.15f||(start&&in.trigger<.35f)||(!start&&in.now-pending>700)) {
                out.cancel=true;Cancel();
            } else {
                // Latch a deliberate full chord, then use the same release
                // hysteresis as dragging. Small analog dips must not restart
                // the stationary two-second timer or make motion unlock it.
                if(!start&&in.grip>.6f&&in.trigger>.6f)start=in.now;
                if(start&&in.now-start>=2000) {
                    phase=Phase::Dragging;offset={saved.right-in.hand.right,saved.up-in.hand.up,saved.forward-in.hand.forward};
                    out.unlock=true;
                }
            }
        }
        if(phase==Phase::Dragging) {
            position=Bounded({in.hand.right+offset.right,in.hand.up+offset.up,in.hand.forward+offset.forward});
            if(in.grip<.35f||in.trigger<.35f) {
                saved=position;out.save=true;phase=Phase::Blocked;owner=0;start=pending=0;
            }
        }
        out.position=position;out.claimed=Claimed();return out;
    }
};
}
