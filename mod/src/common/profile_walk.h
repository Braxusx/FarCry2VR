#pragma once
#include <cmath>
#include <cstdint>
#include "pose_authority.h"

namespace fc2vr::input {
// Keep continuity evidence only. Never store or replay a movement vector.
// Physical left owns walking in either handedness layout.
struct ProfileWalk {
    uint64_t left=0,right=0,last=0;
    bool pending=false,continuing=false,otherLost=false;
    void Invalidate(bool profile){
        if(profile && left)pending=true;
        else *this={};
    }
    bool Sample(uint64_t now,uint64_t leftPath,uint64_t rightPath,bool tracked,
                bool rightTracked,bool accepted,float x,float y){
        const bool held=std::isfinite(x)&&std::isfinite(y)&&
            (std::fabs(x)>.2f||std::fabs(y)>.2f);
        if(!tracked||!leftPath||!held){*this={};return false;}
        const bool fresh=now>=last && now-last<=authority::MaxAgeMs;
        const bool peer=otherLost||!rightTracked||rightPath!=right;
        continuing=!accepted && left==leftPath && fresh && (continuing||(pending&&peer));
        pending=false;
        left=(accepted||continuing)?leftPath:0;
        last=now;right=rightPath;otherLost=!rightTracked;
        return continuing;
    }
};
}
