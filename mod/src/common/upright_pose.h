#pragma once
#include "foliage.h"
namespace fc2vr::foliage {
struct PoseKey {
    unsigned index,n,layout;
    V root;
    float yaw;
    bool same(const PoseKey& k)const{
        return index==k.index && layout==k.layout && n==k.n &&
               (root-k.root).sq()<.0001f && std::fabs(yaw-k.yaw)<.01f;
    }
};
struct Segment { V base,axis; float length; };
struct Pose {
    PoseKey key{};
    uint64_t stamp=0;
    Segment seg[128]{};
};
struct UprightCache {
    Pose slots[24]{};
    const Pose* get(const PoseKey& k,uint64_t now)const{
        for(auto& p:slots)if(p.stamp && now-p.stamp<90000 && p.key.same(k))return &p;
        return nullptr;
    }
    bool record(PoseKey k,float rangeSq,uint64_t now,const treeprobe::Branch* b,const float* lengths){
        if(!(rangeSq>=2.25f*2.25f && rangeSq<=16.f) || !k.n || k.n>128 || !k.layout)return false;
        Pose* dest=slots;
        for(auto& p:slots){
            if(p.stamp && p.key.same(k)){
                if(now-p.stamp<3000)return false;
                dest=&p;break;
            }
            if(p.stamp<dest->stamp)dest=&p;
        }
        unsigned usable=0;
        for(unsigned i=0;i<k.n;i++){
            if(!b[i].Valid())return false;
            usable+=!b[i].skip && b[i].origin[2]>.05f && lengths[i]>.01f;
        }
        if(!usable)return false;
        dest->key=k;dest->stamp=now;
        for(unsigned i=0;i<k.n;i++)
            dest->seg[i]={load(b[i].origin),load(b[i].axis),b[i].skip?0.f:lengths[i]};
        return true;
    }
};
inline V cross3(V a,V b){return {a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x};}
struct Mapping {
    V turn{},point{};
    float denom=1,shift=0;
    V rotate(V v)const{
        V t=cross3(turn,v);
        return v+t+cross3(turn,t)*(1.f/denom);
    }
    // Preserve the point along the segment and the radial offset on its surface.
    bool map(const Pose& pose,unsigned j,const treeprobe::Branch& live,float len,V hit){
        if(j>=pose.key.n || live.skip || !live.Valid())return false;
        auto rest=pose.seg[j];
        V a=load(live.axis),b=rest.axis;
        if(!(len>.01f && len<5 && std::fabs(len-rest.length)<.01f &&
             rest.base.z>0 && a.sq()>.95f && a.sq()<1.05f && b.sq()>.95f && b.sq()<1.05f))return false;
        a=a*(1/std::sqrt(a.sq()));b=b*(1/std::sqrt(b.sq()));
        denom=1+a.dot(b);
        if(denom<.005f)return false;
        turn=cross3(a,b);
        float yaw=pose.key.yaw*.017453293f,c=std::cos(yaw),s=std::sin(yaw);
        V rel=world(hit-pose.key.root,{},c,-s)-load(live.origin);
        float t=rel.dot(a);
        if(!(t>=-.05f && t<=len+.05f && (rel-a*t).sq()<.0144f))return false;
        point=world(rest.base+rotate(rel),pose.key.root,c,s);
        shift=std::sqrt((point-hit).sq());
        return shift>.025f && shift<3.f && point.z>pose.key.root.z;
    }
};
}
