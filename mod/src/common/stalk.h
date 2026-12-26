#pragma once
#include "upright_pose.h"
namespace fc2vr::foliage {
// All radii/lengths in metres. No native pointers retained.
struct Stalk {
    int group[128]{};
    float radius[128]{};
    float limit=0;
    int start=-1,end=-1,blocked=-1;
    float state=-1;
    bool ready(unsigned j,unsigned n)const{
        return n<=128 && j<n && j>0 && start>=0 && unsigned(start)<=j && int(j)<end &&
            end<=int(n) && blocked==0 && std::isfinite(state) && state!=-1.f &&
            limit>.001f && limit<.1f && radius[j]>0 && radius[j]<=.08f;
    }
    // Search forward along one unbroken native group. Never jump a seam,
    // a severed segment, or more than 55 cm along the stalk.
    unsigned thinner(unsigned j,unsigned n,const treeprobe::Branch* b,const float* len,
                     V localHit,V& localTarget)const{
        if(!ready(j,n))return j;
        V last{};
        float path=0;
        for(unsigned k=j;k<unsigned(end);++k){
            if(group[k]!=group[j] || b[k].skip || !b[k].Valid() ||
               !(len[k]>.01f && len[k]<5 && radius[k]>0 && radius[k]<=.08f))break;
            V base=load(b[k].origin),axis=load(b[k].axis);
            if(!(axis.sq()>.95f && axis.sq()<1.05f))break;
            if(k==j){
                V delta=localHit-base;
                float at=std::clamp(delta.dot(axis)/axis.sq(),0.f,len[k]);
                if(!((delta-axis*at).sq()<.01f))break;
                path=len[k]-at;
            }else{
                float seam=std::sqrt((base-last).sq());
                if(!(seam<.04f))break;
                path+=seam;
                float inset=std::min(.06f,len[k]*.4f);
                if(path+inset>.55f)break;
                if(base.z>0 && radius[k]<=limit && radius[k]+.001f<radius[j]){
                    localTarget=base+axis*inset;
                    if((localTarget-localHit).sq()<=.55f*.55f)return k;
                }
                path+=len[k];
            }
            last=base+axis*len[k];
        }
        return j;
    }
};
// Only stable IDs survive an impact. Live geometry is queried anew each time.
struct CutArc {
    struct Part { unsigned tree; int group; };
    Part parts[3]{};
    unsigned count=0,first=0;
    double until=0;
    bool available(unsigned tree,int group)const{
        if(count>=3 || (count && group<0))return false;
        for(unsigned i=0;i<count;i++)if(parts[i].tree==tree && parts[i].group==group)return false;
        return true;
    }
    void note(unsigned tree,int group,unsigned id,bool confirmed){
        if(!count)first=id;
        if(count<3)parts[count++]={tree,group};
        if(!confirmed || group<0 || count>=3)until=0;
    }
    bool follow(double t,double last,bool latched,bool aligned,float speed,float threshold){
        if(!latched || !aligned || !(last>0 && t>last && t-last<.09 && t<=until &&
            speed>=threshold && speed<35 && count && count<3))until=0;
        return until>0;
    }
};
struct Attempts {
    struct Entry {PoseKey key;unsigned branch;uint64_t stamp;};
    Entry rows[16]{};
    unsigned next=0;
    void observe(PoseKey key,unsigned branch,uint64_t now,int changes){
        for(auto& e:rows)if(e.stamp && e.key.same(key) && (changes!=0 || e.branch==branch))e.stamp=0;
        if(!changes && key.layout)rows[next++%16]={key,branch,now};
    }
    bool failed(PoseKey key,unsigned j,uint64_t now)const{
        for(auto& e:rows)if(e.stamp && now-e.stamp<8000 && e.branch==j && e.key.same(key))return true;
        return false;
    }
};
}
