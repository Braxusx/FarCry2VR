#pragma once
#include <algorithm>
#include "tree_probe.h"
namespace fc2vr::foliage {
struct V { float x,y,z;
 V operator+(V b)const{return {x+b.x,y+b.y,z+b.z};}
 V operator-(V b)const{return {x-b.x,y-b.y,z-b.z};}
 V operator*(float k)const{return {x*k,y*k,z*k};}
 float dot(V b)const{return x*b.x+y*b.y+z*b.z;}
 float sq()const{return dot(*this);}
};
inline V load(const float* a){return {a[0],a[1],a[2]};}
inline V world(V a,V root,float c,float s){return root+V{c*a.x-s*a.y,s*a.x+c*a.y,a.z};}
struct Retry {
 float best=1e6f,nearest=1e6f;
 V target{},motion{},stem{};
 unsigned branch=~0u;
 bool ray(V& origin,V& dir)const{
  if(!(best<.034f && motion.sq()>.000004f && motion.sq()<1.f))return false;
  dir=motion*(1.f/std::sqrt(motion.sq()));
  // A small off-centre chord avoids a zero normal at the stem axis.
  V side{dir.y*stem.z-dir.z*stem.y,dir.z*stem.x-dir.x*stem.z,dir.x*stem.y-dir.y*stem.x};
  if(!(side.sq()>.0001f))return false;
  origin=target-dir*.12f+side*(.001f/std::sqrt(side.sq()));
  return true;
 }
 // Find the closest point on an intact moving stalk to the swept edge.
 // Permit extra reach only along the tip, with a much narrower lateral margin.
 void find(const treeprobe::Branch* b,const float* lengths,unsigned n,V root,float yaw,V h0,V t0,V h1,V t1,const float* radii=nullptr,float limit=0){
  bool preferred=false;
  const float c=std::cos(yaw*.017453293f),s=std::sin(yaw*.017453293f);
  for(unsigned j=0;j<n;++j){
   if(b[j].skip || !b[j].Valid())continue;
   bool thin=radii && radii[j]>0 && radii[j]<=limit;
   if(preferred && !thin)continue;
   V a=load(b[j].origin),axis=load(b[j].axis);
   if(!(lengths[j]>.01f && lengths[j]<5.f && axis.sq()>.95f && axis.sq()<1.05f))continue;
   V d=axis*lengths[j];
   V p=world(a,root,c,s),v=world(d,{},c,s);
   for(int i=0;i<=12;++i){
    float f=i/12.f;
    V h=h0+(h1-h0)*f,t=t0+(t1-t0)*f,u=t-h;
    if(!(u.sq()>.04f && u.sq()<1.f))continue;
    u=u*(1.f/std::sqrt(u.sq()));
    for(int k=0;k<=24;++k){
     V point=t+(h-t)*(k/32.f);
     V gap=p+v*std::clamp((point-p).dot(v)/v.sq(),.03f,.97f)-point;
     nearest=std::min(nearest,gap.sq()); float along=gap.dot(u);
     if(gap.sq()>=.034f || (thin==preferred && gap.sq()>=best) || along>.16f || along<-.04f ||
        (gap-u*along).sq()>.13f*.13f)continue;
     // A stationary or parallel candidate cannot produce a usable ray.
     // Do not let it mask a valid sweep on a neighbouring section.
     V travel=(t1-t0)*(1-k/32.f)+(h1-h0)*(k/32.f);
     V unit=world(axis,{},c,s);
     float m=travel.sq();
     if(!(m>.000004f && m<1.f && m*unit.sq()-travel.dot(unit)*travel.dot(unit)>.0001f*m))continue;
     preferred=thin;best=gap.sq();target=point+gap;branch=j;stem=unit;motion=travel;
    }
   }
  }
 }
};
}
