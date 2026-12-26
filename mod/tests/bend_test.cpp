#include "common/foliage_bend.h"
#include <cassert>
#include <cmath>
int main(){
 using namespace foliage_bend;
 auto s=snapshot(0x1020,0xfffffffe,true);
 assert(mode(s,0x1020,3)==1 && mode(s,0x2020,3)==-1 && mode(s,0x1020,201)==-1);
 assert(mode(snapshot(0x1020,10,false),0x1020,11)==0);
 assert(radius(1,1.2f)==.3f && radius(0,1.f)==1.f && radius(-1,1.f)==1.f);
 assert(radius(1,4.f)==4.f && std::isnan(radius(1,NAN)));
}
