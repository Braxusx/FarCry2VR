#include "common/seat_center.h"
#include "common/blade_contact.h"
#include <cassert>
#include <cstdio>
int main(){
 fc2vr::SeatCenter c;
 assert(!c.Update(1,10,true,false));
 assert(!c.Update(1,159,true,false));
 assert(c.Update(1,160,true,false));
 assert(!c.Update(1,360,true,false));
 assert(!c.Update(0,380,false,false));
 assert(!c.Update(1,410,true,false));
 assert(!c.Update(1,640,true,false));
 assert(!c.Update(2,660,true,false));
 assert(c.Update(2,850,true,false));
 assert(!c.Update(0,900,false,true));
 assert(!c.Update(2,910,true,false));
 assert(c.Update(2,1100,true,false));
 fc2vr::BladeContact blade;
 int calls=0,queries=0;
 auto step=[&](double t,float x,float speed,bool tree=false){
    float h[]={x,0,0},tip[]={x,.55f,0};
    return blade.Strike(t,h,tip,speed,6.f,.5f,[&](const float* oldH,const float* oldTip){
        ++queries;
        assert(oldTip[1]==.55f && oldH[1]==0);
        return tree;
    },[&](const float* a,const float* b){
       ++calls;return a[0]*b[0]<0 && a[1]>.3f;
    });
 };
 assert(!step(1,-.05f,10));
 assert(!step(1.01,.05f,5.99f,true) && calls==0 && queries==0);
 assert(step(1.02,-.05f,6.f) && queries==1 && calls>0);
 assert(!step(1.03,.05f,10,true));
 assert(!step(1.04,.05f,0));
 assert(!step(1.05,-.05f,10,true));
 assert(!step(2,.05f,10,true));
 int before=calls;
 assert(step(2.01,-.05f,8,true) && queries==2 && calls==before);
 assert(!step(2.02,.05f,9,true));
 assert(!step(3,.05f,0));
 assert(!step(3.01,-.05f,NAN,true));
 assert(!step(3.02,.05f,40,true));
 puts("PASS seat switching, 6 m/s swoosh gate, sweeping, branch priority, cooldown, tracking gaps and invalid speed");
}
