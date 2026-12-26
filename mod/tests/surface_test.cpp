#include "common/blade_contact.h"
#include <cassert>
using B=fc2vr::BladePush;
int main(){
 assert(fabs(B::pushFraction(.55f)*.55f-.47f)<1e-6);
 float pt[]={0,0,0},old[]={-.01f,0,0},hand[]={-.47f,0,0},center[]={.3f,0,0},v[]={1,2,0},out[3]{};
 float face=.002f,normal=-1;
 bool same=true;
 auto check=[&](float dt=.01f){
    return B::pressure(pt,old,dt,hand,center,v,out,[&](auto a,auto dir,float len,auto n){
       n[0]=normal;
       float dist=(face-a[0])*dir[0];
       return same && dist>=0 && dist<=len;
    });
 };
 assert(check()>.99f && out[0]==1 && out[1]==0);
 assert(check(.1f)==0);
 face=.004f;assert(check()==0);
 face=-.005f;assert(check()>0);
 same=false;assert(check()==0);same=true;
 normal=NAN;assert(check()==0);
 normal=-1;v[0]=0;assert(check()==0);
 v[0]=-1;assert(check()==0);
 old[0]=.01f;face=0;assert(check()==0);
 normal=1;assert(check()==0);
 center[0]=-.1f;assert(check()==0);
 old[0]=0;assert(check()==0);
}
