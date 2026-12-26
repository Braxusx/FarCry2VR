#pragma once
#include "torso_recovery.h"
namespace fc2vr::torso {
// Model samples are captured before foot planting. Keep only pose data,
// never controller positions, game memory pointers or world coordinates.
using Chain=std::array<Matrix,14>;
struct StandingReference {
    Chain relative{};
    uintptr_t rig=0,pawn=0;
    uint64_t since=0,last=0;
    bool ready=false;
    Vec3 offset{0,-.13f,-.15f};
    bool Calibrate(Vec3 neck,const Matrix& anchor){
        Matrix inv;
        if(!detail::Rigid(anchor)||!Inverse(anchor,inv))return false;
        const auto v=arm_detail::Point(neck,inv);
        if(!detail::Finite(v)||std::fabs(v.x)>.12f||v.y<-.30f||v.y>.04f||v.z<-.35f||v.z>-.04f)return false;
        offset=v;return true;
    }
    bool Target(const Matrix& anchor,Matrix& target)const{
        if(!detail::Rigid(anchor))return false;
        const auto neck=arm_detail::Point(offset,anchor);
        target=anchor;target[12]=neck.x;target[13]=neck.y;target[14]=neck.z;
        return detail::Rigid(target);
    }
    void Bind(uintptr_t r,uintptr_t p){
        if(r!=rig || p!=pawn){*this={};rig=r;pawn=p;}
    }
    static bool BasisAt(Vec3 neck,Vec3 heading,Matrix& frame){
        Vec3 front{},right{};
        if(!detail::Finite(neck)||!HeadFacing(heading,front,right))return false;
        frame=arm_detail::Basis(right,front,{0,0,1},neck);
        return true;
    }
    static bool Good(const Chain& pose){
        for(int i=1;i<=13;++i)if(!detail::Affine(pose[i]))return false;
        for(int hip:{2,6}){
            const auto& h=pose[hip];const auto& k=pose[hip+1];const auto& a=pose[hip+2];
            if(h[14]-k[14]<.23f || k[14]-a[14]<.23f || h[14]-a[14]>1.15f)return false;
        }
        return pose[13][14]-pose[1][14]>.35f && pose[13][14]-pose[1][14]<.75f;
    }
    bool Folded(const Chain& pose)const {
        if(!ready)return false;
        for(int hip:{2,6}){
            const float height=pose[hip][14]-pose[hip+2][14];
            const float normal=relative[hip][14]-relative[hip+2][14];
            if(std::isfinite(height) && height<.72f*normal)return true;
        }
        return false;
    }
    bool Observe(uint64_t now,const Chain& raw,const Matrix& frame,const Result& fit){
        if(ready)return false;
        Matrix inv;
        if(!rig||!pawn||!fit.valid||std::fabs(fit.back)>.13f||std::fabs(fit.side)>.12f||
           std::fabs(fit.yaw)>.35f||!Good(raw)||!Inverse(frame,inv)){since=last=0;return false;}
        if(!last||now<last||now-last>120)since=now;
        last=now;
        if(now-since<300)return false;
        for(int i=1;i<=13;++i)relative[i]=Multiply(raw[i],inv);
        ready=Good(relative);return ready;
    }
    bool Restore(const Matrix& frame,Chain& out)const{
        if(!ready||!detail::Rigid(frame))return false;
        for(int i=1;i<=13;++i)out[i]=Multiply(relative[i],frame);
        return Good(out);
    }
};
// Skin branches outside the locomotion chain share the same upright frame.
// Never publish a saved transform into a different bone or an arm follower.
struct SkinReference {
    struct Entry { Matrix local; uint32_t hash; int parent; bool valid; };
    Entry entries[512]{};
    void Save(int i,uint32_t hash,int parent,const Matrix& world,const Matrix& inv){
        if(i<0||i>=512)return;
        auto& e=entries[i];e={Multiply(world,inv),hash,parent,false};
        e.valid=detail::Affine(e.local) && std::fabs(e.local[12])<2 &&
                std::fabs(e.local[13])<2 && std::fabs(e.local[14])<2;
    }
    bool Read(int i,uint32_t hash,int parent,const Matrix& target,Matrix& out)const{
        if(i<0||i>=512)return false;
        const auto& e=entries[i];
        if(!e.valid||hash!=e.hash||parent!=e.parent)return false;
        out=Multiply(e.local,target);return detail::Affine(out);
    }
};
inline bool NeedsRecovery(const Result& fit,bool standing){
    return fit.valid && standing && (fit.apply || fit.back<-.20f);
}
}
