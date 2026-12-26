#pragma once
#include "headset_body_yaw.h"

namespace fc2vr::gps_heading {
struct Draw {
    const void* anchor{};
    float transferred{}, raw{}, corrected{};
    bool used{};
    void Apply(const void* entity,float* result,float* out) {
        if(!anchor || entity!=anchor || !out || result!=out
            || !std::isfinite(transferred) || !std::isfinite(out[2])) return;
        raw=out[2];
        corrected=transferred==0 ? raw : body_yaw::Wrap(raw-transferred);
        out[2]=corrected;
        used=true;
    }
    void AlignMarkers(const void* entity,float (&m)[4][4]) const {
        if(!used || entity!=anchor || transferred==0) return;
        const float c=std::cos(transferred), s=std::sin(transferred);
        for(int i=0;i<3;i++){
            const float x=m[i][0],y=m[i][1];
            m[i][0]=c*x+s*y;
            m[i][1]=c*y-s*x;
        }
    }
};
}
