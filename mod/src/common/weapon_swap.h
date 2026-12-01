#pragma once
#include "pose_frame.h"
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace fc2vr::weapon_swap {
using tracking::Vec3;

// Find the first intersection of the gun's sight line with a padded pickup box.
// Padding lets a narrow barrel or receiver be selected without a steady pixel-perfect aim.
inline bool Intersects(Vec3 from,Vec3 direction,Vec3 low,Vec3 high,float range,float& distance) {
    const float p[]={from.x,from.y,from.z},d[]={direction.x,direction.y,direction.z};
    const float lo[]={low.x,low.y,low.z},hi[]={high.x,high.y,high.z};
    float enter=0,leave=range;
    for(int i=0;i<3;++i) {
        if(!std::isfinite(p[i]) || !std::isfinite(d[i]) || !std::isfinite(lo[i]) || !std::isfinite(hi[i])
            || hi[i]<lo[i] || hi[i]-lo[i]>2.5f) return false;
        if(std::fabs(d[i])<.0001f) {
            if(p[i]<lo[i]-.06f || p[i]>hi[i]+.06f) return false;
        } else {
            float a=(lo[i]-.06f-p[i])/d[i],b=(hi[i]+.06f-p[i])/d[i];
            enter=std::max(enter,std::min(a,b));leave=std::min(leave,std::max(a,b));
        }
    }
    distance=enter;return enter<=leave && leave>.04f;
}
struct Offer {
    uint64_t target=0;
    uintptr_t weapon=0;
    uint64_t generation=0,hand=0;
    bool selected=false;
    uint32_t incoming=0,outgoing=0,category=0;
    uintptr_t replacement=0;
    bool worldUse=false;

    bool SamePickup(const Offer& other) const {
        return target==other.target && replacement==other.replacement && incoming==other.incoming
            && outgoing==other.outgoing && category==other.category;
    }
    bool SameExchange(const Offer& other) const {
        return SamePickup(other) && weapon==other.weapon && generation==other.generation && hand==other.hand;
    }
};
// A quick Use tap can fall between two native interaction polls. Keep the
// original exchange until Dunia selects it, then deliver one button press.
struct UsePress {
    Offer wanted{};
    uint64_t since=0,sent=0;
    bool claimed=false;

    bool Update(bool down,bool fresh,bool allowed,const Offer& live,uint64_t now) {
        if(!down) claimed=false;
        if(fresh) {
            wanted={};sent=0;
            claimed=allowed && live.target && !live.worldUse;
            if(claimed) {wanted=live;since=now;}
        }
        if(!allowed || now-since>500 || (live.target && !live.SameExchange(wanted))
            || (sent && (now-sent>=140 || !live.selected))) wanted={};
        if(!wanted.target || !live.selected || !live.SameExchange(wanted)) return false;
        if(!sent) sent=now;
        return true;
    }
};
class Hold {
    Offer started{};
    uint64_t since=0;
    bool down=false,timing=false;
public:
    bool Use(bool pressed,Offer offer,uint64_t now,uint64_t holdMs) {
        if(!pressed) {*this={};return false;}
        // This button belongs to weapon selection. A missed or interrupted
        // hold must never emit a general world Use on the adjacent door.
        if(!down) {down=true;started=offer;since=now;}
        if(!started.target || !offer.SameExchange(started) || now<since) {
            started.target=0;return false;
        }
        if(!offer.selected) {if(timing) started.target=0;return false;}
        if(!timing) {timing=true;since=now;}
        return now-since>=holdMs;
    }
};
}
