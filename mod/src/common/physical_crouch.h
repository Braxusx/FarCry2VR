#pragma once
#include <cmath>
#include <cstdint>

namespace fc2vr::tracking {
// The native action toggles crouch. Issue it once per physical crossing and
// only undo a crouch acquired by this gesture on the same local character.
class PhysicalCrouch {
    std::uintptr_t owner=0;
    bool low=false,owned=false,armed=false;
public:
    bool Owned() const {return owned;}
    bool Step(std::uintptr_t pawn, bool tracked, float drop, unsigned requested, unsigned effective) {
        if(pawn!=owner) {*this={};owner=pawn;}
        if(!pawn || !tracked || !std::isfinite(drop)) {armed=false;return false;}
        if(owned && requested!=1) owned=false; // another native action took over
        if(drop<=.15f) {
            low=false;armed=true;
            if(owned && requested==1 && effective==1) {owned=false;return true;}
        } else if(armed && !low && drop>=.32f) {
            low=true;
            if(requested==0 && effective==0) {owned=true;return true;}
        }
        return false;
    }
};

class CrouchEyeHeight {
    std::uintptr_t owner=0;
    float standing=0;
    bool have=false,returning=false;
    double lastOwned=0;
public:
    float Correction(std::uintptr_t pawn,float height,bool physical,unsigned requested,unsigned effective,double now) {
        if(pawn!=owner || !pawn || !std::isfinite(height)) {*this={};owner=pawn;}
        if(!pawn || !std::isfinite(height))return 0;
        if(physical) {returning=have;lastOwned=now;}
        else if(now<lastOwned || now-lastOwned>1000) returning=false;
        if(returning && have) {
            const float fix=standing-height;
            if(physical || effective==1 || (requested==0 && fix>.025f)) {
                if(fix>=-.1f && fix<1.2f)return fix>0 ? fix : 0;
            }
            returning=false;
        }
        if(!physical && requested==0 && effective==0) {standing=height;have=true;}
        return 0;
    }
};
}
