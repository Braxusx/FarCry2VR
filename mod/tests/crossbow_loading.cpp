#include "../src/common/crossbow_loading.h"
#include <cassert>
#include <cstdio>
using namespace fc2vr::crossbow_loading;
int main(){
 NativePistolPose original;auto grip=GripPose(original);
 assert(grip.wrist[4]>.99f && grip.wrist[5]==0); // nose toward fingertips
 assert(detail::Rigid(grip.wrist));
 assert(grip.wrist[12]-.245f>0); // tail clears the wrist
 auto turn=Identity();turn[0]=0;turn[1]=-1;turn[4]=1;turn[5]=0;
 auto guided=GuidePose(Identity(),turn,.7f);
 for(int i=0;i<3;++i)assert(std::fabs((guided[12+i]-guided[4+i]*GripToCenter)-(Identity()[12+i]-Identity()[4+i]*GripToCenter))<1e-5f);
 auto rail=Identity(),held=Identity();
 Seating s;
 auto sample=[&](float along,unsigned seq,unsigned ms,bool held=true){
     auto bolt=Identity();bolt[13]=along;
     return s.Sample(held,RailContact(bolt,rail,1),seq,ms);
 };
 assert(!sample(0,1,100));assert(!sample(0,2,200));
 assert(!sample(.2f,3,210));assert(s.docked);
 assert(!sample(.10f,4,220));assert(s.progress>.4f && s.progress<.5f);
 assert(!sample(0,4,225));assert(sample(0,5,230));
 s.CancelContact();sample(.2f,6,240);assert(!sample(0,7,400));
 sample(.2f,8,410);assert(!sample(.03f,9,420,false));assert(!sample(0,10,430));
 held[12]=.20f;assert(!RailContact(held,rail,1).onRail);
 held=Identity();held[0]=-1;held[5]=-1;assert(!RailContact(held,rail,1).onRail);
 assert(!RailContact(rail,rail,0).onRail);
 puts("PASS: front docking, partial pull, stale samples, tracking gaps and release");
}
