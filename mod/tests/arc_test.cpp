#include "common/stalk.h"
#include <cassert>
using namespace fc2vr::foliage;
int main(){
 CutArc a;
 a.until=1.15;a.note(21,3,55,true);
 assert(a.first==55 && a.follow(1.01,1,true,true,6,6));
 assert(!a.available(21,3) && a.available(21,4) && a.available(22,3));
 auto b=a;
 assert(!b.follow(1.02,1.01,true,true,5.9f,6) && !b.follow(1.03,1.02,true,true,12,6));
 b=a;assert(!b.follow(1.16,1.14,true,true,9,6));
 b=a;assert(!b.follow(1.11,1,true,true,10,6));
 b=a;assert(!b.follow(1.01,1,true,false,10,6));
 b=a;assert(!b.follow(1.01,1,false,true,10,6));
 b=a;b.note(22,3,56,false);assert(!b.follow(1.01,1,true,true,10,6));
 a.note(21,4,56,true);a.note(22,3,57,true);
 assert(a.count==3 && !a.available(23,1) && !a.follow(1.04,1.03,true,true,9,6));
 fc2vr::treeprobe::Branch stems[2]{};
 stems[0].axis[2]=stems[1].axis[2]=1;
 stems[1].origin[1]=.12f;
 float lengths[]={1,1},radius[]={.070f,.040f};
 auto choose=[&](){
    Retry r;r.find(stems,lengths,2,{.55f,0,0},0,{0,-.1f,.5f},{.55f,-.1f,.5f},{0,0,.5f},{.55f,0,.5f},radius,.055f);
    return r.branch;
 };
 assert(choose()==1);
 stems[1].origin[1]=.14f;assert(choose()==0);
 lengths[0]=0;assert(choose()==~0u);
}
