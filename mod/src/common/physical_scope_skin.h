#pragma once
#include "late_pose.h"
#include "pose_authority.h"
#include <cstring>

namespace fc2vr::physical_scope {
struct SkinOwner {
    std::uintptr_t weapon=0,graphics=0,bones=0;
    std::uint32_t key=0;
    bool operator==(const SkinOwner& b)const{return weapon==b.weapon&&graphics==b.graphics&&bones==b.bones&&key==b.key;}
};
inline bool SkinMatrixNear(const presentation::Matrix& a,const presentation::Matrix& b,float position=.00003f) {
    for(unsigned i=0;i<16;++i)if(!std::isfinite(a[i])||!std::isfinite(b[i])
        ||std::fabs(a[i]-b[i])>(i>=12&&i<15?position:.00001f))return false;
    return true;
}
struct SkinFrame {
    static constexpr unsigned Capacity=64;
    SkinOwner owner{};
    authority::Stamp source{};
    const presentation::Matrix* output=nullptr;
    unsigned count=0;
    presentation::Matrix frame{},raw[Capacity]{};
    bool Capture(SkinOwner next,authority::Stamp stamp,const presentation::Matrix* models,unsigned bones,
            const presentation::Matrix* bind,const std::int32_t* remap,const presentation::Matrix* data,
            unsigned size,bool skipBind,unsigned frameBone,const presentation::Matrix& expectedBind) {
        using namespace presentation;
        if(!next.weapon||!next.graphics||!next.bones||!next.key||!models||!remap||!data
            ||!bones||bones>Capacity||!size||size>Capacity||frameBone>=bones||skipBind||!bind
            ||!detail::Rigid(models[frameBone]))return false;
        bool seen=false;
        for(unsigned i=0;i<size;++i) {
            if(remap[i]<0||unsigned(remap[i])>=bones)return false;
            if(unsigned(remap[i])==frameBone&&!SkinMatrixNear(bind[i],expectedBind))return false;
            const auto expected=Multiply(bind[i],models[remap[i]]);
            if(!SkinMatrixNear(data[i],expected))return false;
            seen=seen||unsigned(remap[i])==frameBone;
        }
        if(!seen)return false;
        owner=next;source=stamp;output=data;count=size;frame=models[frameBone];
        std::memcpy(raw,data,size*sizeof(Matrix));return true;
    }
    bool Matches(SkinOwner current,const authority::Stamp& stamp,std::uint64_t now,
            const presentation::Matrix* data,unsigned size,const presentation::Matrix& expectedFrame) const {
        return current==owner && output==data && count==size && count && count<=Capacity
            && authority::Fresh(source,stamp,now,1) && SkinMatrixNear(frame,expectedFrame)
            && !std::memcmp(raw,data,count*sizeof(presentation::Matrix));
    }
};
}
