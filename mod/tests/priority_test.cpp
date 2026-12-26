#include "common/foliage_bend.h"
#include "common/blade_contact.h"
#include <cassert>
int main(){
 using namespace foliage_bend;
 for(float dist:{1.391f,1.209f,.48f,.28f}){
   assert(outside(1,1.102f,dist,0));
   assert(!outside(0,1.102f,dist,0));
   assert(!outside(-1,1.102f,dist,0));
 }
 assert(!outside(1,1.102f,.275f,0));
 assert(outside(1,1.102f,.2f,-.2f));
 assert(!outside(1,1.102f,NAN,0));
 fc2vr::BladePush p;
 assert(!p.valid && p.scale==1);
 float base[]={1,2,3},end[]={1,2.55f,3},v[3];
 p.set(base,end,true);p.point(v,1);
 assert(v[1]==end[1] && p.valid && p.scale==.2f);
 p.set(base,end,false);p.point(v,.5f);
 assert(p.scale==1 && fabs(v[1]-2.275f)<.00001f);
}
