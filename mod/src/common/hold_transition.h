#pragma once
#include "late_pose.h"

namespace fc2vr::presentation {
namespace hold_detail {
using Quaternion=std::array<float,4>;
inline Quaternion Rotation(const Matrix& m) {
    Quaternion q{};
    const float t=m[0]+m[5]+m[10];
    if(t>0) {
        const float s=2*std::sqrt(t+1);q={(m[6]-m[9])/s,(m[8]-m[2])/s,(m[1]-m[4])/s,s*.25f};
    } else {
        unsigned i=m[0]>m[5]?0:1;if(m[10]>m[i*4+i]) i=2;
        const unsigned j=(i+1)%3,k=(i+2)%3;
        const float s=2*std::sqrt(1+m[i*4+i]-m[j*4+j]-m[k*4+k]);
        q[i]=s*.25f;q[j]=(m[i*4+j]+m[j*4+i])/s;q[k]=(m[i*4+k]+m[k*4+i])/s;
        q[3]=(m[j*4+k]-m[k*4+j])/s;
    }
    return q;
}
inline Matrix Blend(const Matrix& a,const Matrix& b,float t) {
    auto qa=Rotation(a),qb=Rotation(b);float dot=0,length=0;
    for(unsigned i=0;i<4;++i) dot+=qa[i]*qb[i];
    for(unsigned i=0;i<4;++i) { qa[i]=qa[i]*(1-t)+qb[i]*(dot<0?-t:t);length+=qa[i]*qa[i]; }
    for(auto& v:qa) v/=std::sqrt(length);
    const float x=qa[0],y=qa[1],z=qa[2],w=qa[3];
    Matrix out={1-2*(y*y+z*z),2*(x*y+z*w),2*(x*z-y*w),0,
        2*(x*y-z*w),1-2*(x*x+z*z),2*(y*z+x*w),0,
        2*(x*z+y*w),2*(y*z-x*w),1-2*(x*x+y*y),0,0,0,0,1};
    for(unsigned i=12;i<15;++i) out[i]=a[i]*(1-t)+b[i]*t;
    return out;
}
}

// Blend only an equipment pose change, in controller-local coordinates. The
// current controller transform is applied afterwards, so this cannot add hand
// tracking latency. A mode reversal starts at the last displayed local pose.
class HoldTransition {
    std::uintptr_t owner=0;
    Matrix from=Identity(),shown=Identity();
    double start=0,last=0;
    bool valid=false,map=false;
public:
    bool Update(std::uintptr_t rig,double now,bool eligible,bool mapMode,const Matrix& target,Matrix& out) {
        if(!eligible || !rig || !std::isfinite(now) || !detail::Rigid(target)) { *this={};return false; }
        if(!valid || owner!=rig || now<last || now-last>.25) {
            owner=rig;valid=true;map=mapMode;from=shown=target;start=now-.18;
        } else if(mapMode!=map) { from=shown;start=now;map=mapMode; }
        last=now;
        const float t=static_cast<float>((now-start)/.18);
        shown=t>=1?target:t<=0?from:hold_detail::Blend(from,target,t*t*(3-2*t));
        out=shown;return true;
    }
};
}
