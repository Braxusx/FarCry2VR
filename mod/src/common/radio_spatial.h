#pragma once
#include <algorithm>
#include <cmath>

namespace fc2vr::radio {
struct Point { float x,y,z; };
struct Direction { float pan=0, rear=0; };

inline Direction Bearing(Point car,Point head,Point right,Point forward) {
    const Point d{car.x-head.x,car.y-head.y,car.z-head.z};
    const float length=std::sqrt(d.x*d.x+d.y*d.y+d.z*d.z);
    if(!std::isfinite(length)) return {};
    auto projection=[&](Point axis) {
        const float value=(d.x*axis.x+d.y*axis.y+d.z*axis.z)/std::max(.5f,length);
        return std::isfinite(value) ? std::clamp(value,-1.f,1.f) : 0.f;
    };
    return {projection(right),std::max(0.f,-projection(forward))};
}

// Headphone point source. Keep the mono delay line warm in the cabin so
// crossing the door can blend from the original stereo without a gap.
struct SpatialMix {
    float history[256]{};
    unsigned cursor=0;
    float pan=0,rear=0,blend=0,low=0;
    void Render(float* out,const float* in,unsigned count,unsigned rate,
                bool exterior,Direction target,float start,float volume) {
        const float smooth=1-std::exp(-1.f/(.012f*rate));
        const float filter=1-std::exp(-15080.f/rate);
        const float delay=std::min(254.f,.00062f*rate);
        const float step=(volume-start)/count;
        for(unsigned i=0;i<count;++i) {
            const float l=in[2*i],r=in[2*i+1],gain=start+step*(i+1);
            const float mono=.5f*(l+r);
            low+=filter*(mono-low);
            pan+=smooth*(target.pan-pan);
            rear+=smooth*(target.rear-rear);
            blend+=smooth*(float(exterior)-blend);
            if(!exterior && blend<.0001f) blend=0;
            history[cursor]=mono+.55f*rear*(low-mono);
            const float lag=std::fabs(pan)*delay;
            const unsigned whole=unsigned(lag);
            const float a=history[(cursor-whole)&255];
            const float farEar=(a+(lag-whole)*(history[(cursor-whole-1)&255]-a))
                               *(1-.68f*std::fabs(pan));
            const float nearEar=history[cursor];
            out[2*i]=gain*(l+blend*((pan>0 ? farEar : nearEar)-l));
            out[2*i+1]=gain*(r+blend*((pan<0 ? farEar : nearEar)-r));
            cursor=(cursor+1)&255;
        }
    }
};
}
