#pragma once
#include "hold_transition.h"
#include <algorithm>
#include <cstdint>

namespace fc2vr::physical_scope {
using presentation::Matrix;
struct StabilizationOwner {
    std::uintptr_t weapon=0,skeleton=0,graphics=0;
    std::uint64_t generation=0,hand[2]{},room=0;
    bool twoHand=false;
    bool operator==(const StabilizationOwner& b) const {
        return weapon==b.weapon && skeleton==b.skeleton && graphics==b.graphics
            && generation==b.generation && hand[0]==b.hand[0] && hand[1]==b.hand[1]
            && room==b.room && twoHand==b.twoHand;
    }
};
inline float RotationAngle(const Matrix& a,const Matrix& b) {
    const auto qa=presentation::hold_detail::Rotation(a),qb=presentation::hold_detail::Rotation(b);
    double dot=0,aa=0,bb=0;
    for(unsigned i=0;i<4;++i){dot+=double(qa[i])*qb[i];aa+=double(qa[i])*qa[i];bb+=double(qb[i])*qb[i];}
    return static_cast<float>(2*std::acos(std::clamp(std::fabs(dot)/std::sqrt(aa*bb),0.,1.)));
}
// Only controller orientation enters this filter. Animation/recoil, eye pose
// and the current physical grip position never become filter history.
class Stabilizer {
    StabilizationOwner owner{};
    Matrix shown=presentation::Identity(),correction=presentation::Identity();
    std::uint64_t sequence=0;
    double last=0;
    bool have=false;
public:
    static constexpr float MaxCorrection=.020943951f; // 1.2 degrees, only inside the scope eye box
    void Clear(){*this={};}
    bool Update(const StabilizationOwner& next,std::uint64_t sample,double now,
            bool aligned,float seconds,const Matrix& controller,Matrix& output,bool ads=false) {
        using namespace presentation;
        if(!aligned || !next.weapon || !sample || !std::isfinite(now) || !std::isfinite(seconds)
            || seconds<=0 || !detail::Rigid(controller)) {
            Clear();output=Identity();return false;
        }
        Matrix target=controller;target[12]=target[13]=target[14]=0;
        const bool reset=!have || !(next==owner) || sample<sequence || now<last || now-last>.1;
        if(reset) {shown=target;correction=Identity();owner=next;have=true;}
        else if(sample==sequence) {output=correction;return true;}
        else {
            const float error=RotationAngle(shown,target);
            // Tiny tremors receive the full short time constant. Intentional
            // movement rapidly reduces it, and a sudden turn bypasses it.
            const double dt=now-last;
            const float knee=ads?.034906586f:.017453293f;
            const float tau=(ads?std::clamp(seconds*2.f,.09f,.14f):std::min(seconds,.1f))/(1+(error/knee)*(error/knee));
            const float alpha=error>(ads?.08726646f:.043633232f) || dt<=0 ? 1.f : static_cast<float>(1-std::exp(-dt/tau));
            shown=hold_detail::Blend(shown,target,alpha);
            const float lag=RotationAngle(shown,target);
            const float maximum=ads?.034906586f:MaxCorrection;
            if(lag>maximum)shown=hold_detail::Blend(target,shown,maximum/lag);
            Matrix inverse;
            if(!Inverse(target,inverse)){Clear();output=Identity();return false;}
            correction=Multiply(inverse,shown);
            correction[12]=correction[13]=correction[14]=0;
            if(!detail::Rigid(correction)){Clear();output=Identity();return false;}
        }
        last=now;sequence=sample;output=correction;return true;
    }
};
// Apply one correction around the current supported right grip. The torso is
// untouched; a free left hand is untouched; a support hand rides the same gun.
inline bool StabilizeControllers(presentation::Matrix* grips,const presentation::Matrix& rotation,bool supported,tracking::Vec3 shift={}) {
    using namespace presentation;
    if(!grips||!detail::Finite(shift)||!detail::Rigid(rotation)||!detail::Rigid(grips[1])
        || (supported&&!detail::Rigid(grips[0])))return false;
    Matrix pivot=rotation;
    for(unsigned j=0;j<3;++j) {
        double value=grips[1][12+j];
        for(unsigned k=0;k<3;++k)value-=double(grips[1][12+k])*rotation[k*4+j];
        pivot[12+j]=static_cast<float>(value);
    }
    pivot[12]+=shift.x;pivot[13]+=shift.y;pivot[14]+=shift.z;
    auto right=Multiply(grips[1],pivot);
    right[12]=grips[1][12]+shift.x;right[13]=grips[1][13]+shift.y;right[14]=grips[1][14]+shift.z;
    const auto left=supported?Multiply(grips[0],pivot):grips[0];
    if(!detail::Rigid(right)||!detail::Rigid(left))return false;
    grips[1]=right;if(supported)grips[0]=left;return true;
}
}
