#include "common/foliage.h"
#include <cassert>
#include <cstdio>
using namespace fc2vr::foliage;
int main(){
 fc2vr::treeprobe::Branch b[2]{};
 float lengths[]={1,0}; b[0].axis[2]=1;b[1].origin[2]=1;
 auto test=[&](float x,float y){
  Retry r;
  r.find(b,lengths,2,{x,y,0},0,{0,-.2f,.5f},{.55f,-.2f,.5f},{0,.2f,.5f},{.55f,.2f,.5f});
  return r.best;
 };
 assert(test(.68f,0)<.02f && test(.72f,0)>1);
 assert(test(.55f,.28f)<.01f && test(.55f,.30f)<.011f && test(.55f,.32f)<.015f && test(.55f,.34f)>1);
 assert(test(.55f,0)<1e-6f);
 b[0].skip=1;assert(test(.57f,0)>1);
 b[0].skip=0;lengths[0]=0;assert(test(.58f,0)>1);lengths[0]=1;
 Retry r;V o,u;
 r.find(b,lengths,2,{.6f,0,0},0,{0,-.2f,.5f},{.55f,-.2f,.5f},{0,.2f,.5f},{.55f,.2f,.5f});
 assert(r.ray(o,u) && r.branch==0 && u.y>.999f && fabs(o.y+.12f)<.0001f);
 r.motion={0,0,0};assert(!r.ray(o,u));
 b[1].origin[0]=0;b[0].origin[0]=NAN;assert(test(.58f,0)>1);
 V p=world({1,0,1},{2,3,4},0,1);assert(p.x==2&&p.y==4&&p.z==5);
 puts("PASS swept contact, forward/lateral limits, disabled, disconnected, invalid, yaw");
}
