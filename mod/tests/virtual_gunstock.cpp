#include "../src/common/virtual_gunstock.h"
#include <cassert>
#include <cstdio>
using namespace fc2vr::presentation;
using namespace fc2vr::physical_scope;
using fc2vr::virtual_gunstock::Filter;
static Matrix Pose(float angle,float x){auto m=Identity();m[0]=m[5]=std::cos(angle);m[1]=std::sin(angle);m[4]=-m[1];m[12]=x;m[14]=1.4f;return m;}
int main(){
 assert(fc2vr::virtual_gunstock::Sniper(0x3f2a9792u));assert(fc2vr::virtual_gunstock::Sniper(0xd3f3fb35u));assert(fc2vr::virtual_gunstock::Sniper(0xdee682f4u));
 assert(!fc2vr::virtual_gunstock::Sniper(0x70ad3c10u));assert(!fc2vr::virtual_gunstock::Sniper(0));
 StabilizationOwner owner{1,2,3,4,{5,6},7,true};Filter filter;Matrix shown;
 double rawP=0,filteredP=0,rawR=0,filteredR=0;
 for(unsigned i=1;i<=450;++i){float phase=std::sin(i*6.283185307f*10/90);auto target=Pose(phase*.008726646f,phase*.005f);
  assert(filter.Update(owner,i,i/90.,1,target,shown));
  if(i>90){rawP+=target[12]*target[12];filteredP+=shown[12]*shown[12];rawR+=phase*phase*.008726646f*.008726646f;const float a=RotationAngle(Identity(),shown);filteredR+=a*a;}
 }
 printf("virtual stock tremor RMS: position %.3f, rotation %.3f of raw\n",std::sqrt(filteredP/rawP),std::sqrt(filteredR/rawR));
 assert(filteredP<rawP*.05&&filteredR<rawR*.05);
 auto fast=Pose(.8f,.8f);assert(filter.Update(owner,451,451/90.,1,fast,shown));assert(std::fabs(shown[12]-.8f)<1e-6f&&RotationAngle(shown,fast)<1e-4f);
 owner.twoHand=false;assert(!filter.Update(owner,452,452/90.,1,fast,shown));owner.twoHand=true;
 auto reacquire=Pose(.2f,.3f);assert(filter.Update(owner,453,453/90.,1,reacquire,shown));assert(RotationAngle(shown,reacquire)<1e-4f&&shown[12]==reacquire[12]);
 for(unsigned i=454;i<600;++i){auto p=Pose((i-453)*.02f,(i-453)*.02f+.3f);assert(filter.Update(owner,i,i/90.,1,p,shown));assert(std::fabs(shown[12]-p[12])<=.04001f&&RotationAngle(shown,p)<=.06983f);}
 Matrix pair[3]={Pose(.1f,.4f),Pose(.2f,0),Identity()};auto left=pair[0],right=pair[1];Matrix inv;assert(Inverse(right,inv));auto relative=Multiply(left,inv);
 assert(StabilizeControllers(pair,Pose(.01f,0),true,{.02f,.01f,0})); // use zero-translation rotation below
 assert(Inverse(pair[1],inv));auto after=Multiply(pair[0],inv);for(int j=0;j<16;++j)assert(std::fabs(relative[j]-after[j])<1e-4f);
 puts("PASS: rotational/positional smoothing, fast movement, grip release/reacquire, drift limits and rigid two-hand relationship");
}
