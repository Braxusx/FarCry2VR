#pragma once
#include <cmath>
#include <cstdint>
#include <cstring>

namespace fc2vr::diagnostic {
// Native Bone::model's fourth column is opaque storage. Match the existing arms
// reader by normalizing only a diagnostic copy, never the game's buffer.
inline void WheelCopyAffine(const float* native,float* out) {
    for (int i=0;i<4;++i) {
        for (int j=0;j<3;++j) out[4*i+j]=native[4*i+j];
        out[4*i+3]=i==3?1.0f:0.0f;
    }
}
// Read-only, row-vector matrix measurements. Reject scale, reflection and shear:
// their trace is not a rotation angle and would make the diagnostic misleading.
inline bool WheelRigid(const float* m) {
    if (!m) return false;
    for (int i=0;i<16;++i) if (!std::isfinite(m[i])) return false;
    if (std::fabs(m[3])>.002f || std::fabs(m[7])>.002f || std::fabs(m[11])>.002f
        || std::fabs(m[15]-1)>.002f) return false;
    for (int i=0;i<3;++i) for (int j=i;j<3;++j) {
        float d=0; for (int k=0;k<3;++k) d+=m[4*i+k]*m[4*j+k];
        if (std::fabs(d-(i==j?1.0f:0.0f))>.02f) return false;
    }
    const float det=m[0]*(m[5]*m[10]-m[6]*m[9])
        -m[1]*(m[4]*m[10]-m[6]*m[8])+m[2]*(m[4]*m[9]-m[5]*m[8]);
    return std::fabs(det-1.0f)<.03f;
}
inline bool WheelRelative(const float* wheel,const float* parent,float* out) {
    if (!out || !WheelRigid(wheel) || !WheelRigid(parent)) return false;
    float r[16]{};
    for (int i=0;i<3;++i) for (int j=0;j<3;++j)
        for (int k=0;k<3;++k) r[4*i+j]+=wheel[4*i+k]*parent[4*j+k];
    for (int j=0;j<3;++j) for (int k=0;k<3;++k)
        r[12+j]+=(wheel[12+k]-parent[12+k])*parent[4*j+k];
    r[15]=1;
    if (!WheelRigid(r)) return false;
    std::memcpy(out,r,sizeof r); return true;
}
inline bool WheelAngle(const float* neutral,const float* current,float& degrees) {
    if (!WheelRigid(neutral) || !WheelRigid(current)) return false;
    float trace=0;
    for (int i=0;i<3;++i) for (int j=0;j<3;++j) trace+=neutral[4*i+j]*current[4*i+j];
    float cosine=(trace-1)*.5f;
    if (cosine>1) cosine=1; if (cosine<-1) cosine=-1;
    degrees=std::acos(cosine)*57.2957795131f; return true;
}
struct WheelTraceKey {
    uintptr_t skeleton=0,bones=0;
    uint64_t hold=0;
    int count=0,wheel=-1,parent=-1;
    bool operator==(const WheelTraceKey& b) const {
        return skeleton==b.skeleton && bones==b.bones && hold==b.hold
            && count==b.count && wheel==b.wheel && parent==b.parent;
    }
    bool Valid() const {
        return skeleton && bones && count>0 && count<=512 && wheel>=0 && wheel<count
            && parent>=0 && parent<count && parent!=wheel;
    }
};
struct WheelTraceSample { bool calibrated=false,started=false; float degrees=-1; };
class WheelNeutral {
    WheelTraceKey key_{};
    float neutral_[16]{};
    float settling_[16]{};
    double last_=0,settleStart_=0;
    unsigned settleSamples_=0;
    bool seen_=false,calibrated_=false;
public:
    void Reset() { key_={};last_=settleStart_=0;settleSamples_=0;seen_=calibrated_=false; }
    bool Observe(const WheelTraceKey& key,double seconds,float desired,float axis,
                 const float* relative,WheelTraceSample& out) {
        out={};
        if (!key.Valid() || !std::isfinite(seconds) || seconds<0
            || !std::isfinite(desired) || !std::isfinite(axis) || std::fabs(axis)>1.001f
            || !WheelRigid(relative)) { Reset(); return false; }
        if (!seen_ || !(key==key_) || seconds<last_ || seconds-last_>.75) {
            Reset(); key_=key; seen_=true;
        }
        const double previous=last_;last_=seconds;
        if (!calibrated_) {
            if (std::fabs(desired)<3.0f && std::fabs(axis)<.04f) {
                float drift=0;
                if (!settleSamples_ || !WheelAngle(settling_,relative,drift) || drift>=.5f) {
                    std::memcpy(settling_,relative,sizeof settling_);settleStart_=seconds;settleSamples_=1;
                } else if (seconds>previous) ++settleSamples_;
                if (seconds-settleStart_>=.299 && settleSamples_>=4) {
                    std::memcpy(neutral_,relative,sizeof neutral_);calibrated_=true;out.started=true;
                }
            } else settleSamples_=0;
        }
        out.calibrated=calibrated_;
        if (calibrated_) return WheelAngle(neutral_,relative,out.degrees);
        return true;
    }
};
}
