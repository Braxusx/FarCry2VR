#include "common/stalk.h"
#include <cassert>
#include <cstdio>
using namespace fc2vr::foliage;
int main(){
    Stalk s{};
    s.limit=.055f;s.start=1;s.end=4;s.state=0;s.blocked=0;
    fc2vr::treeprobe::Branch b[4]{};
    float len[]={0,.3f,.3f,.3f};
    for(int i=1;i<4;i++){
        b[i].axis[2]=1;b[i].origin[2]=.3f*i;s.group[i]=7;
    }
    s.radius[1]=.06f;s.radius[2]=.055f;s.radius[3]=.025f;
    V target{};
    auto pick=[&](float height=.5f){return s.thinner(1,4,b,len,{.045f,0,height},target);};
    assert(pick()==2 && std::fabs(target.z-.66f)<.0001f);
    s.radius[2]=.056f;
    assert(pick()==3 && pick(.31f)==1);
    b[2].skip=1;assert(pick()==1);b[2].skip=0;
    s.group[2]=6;assert(pick()==1);s.group[2]=7;
    b[2].origin[0]=.15f;assert(pick()==1);b[2].origin[0]=0;
    s.blocked=1;assert(pick()==1);s.blocked=0;
    s.state=-1;assert(pick()==1);s.state=0;
    s.radius[1]=.035f;assert(pick()==3);
    s.radius[1]=.022f;assert(pick()==1);
    Attempts a;PoseKey k{15,81,21,{0,0,0},0},other=k;other.index++;
    assert(!a.failed(k,1,1000));
    a.observe(k,1,1000,0);assert(a.failed(k,1,1400));
    assert(!a.failed(k,2,1400) && !a.failed(other,1,1400));
    assert(!a.failed(k,1,9000));
    a.observe(k,1,9200,0);a.observe(k,2,9700,3);assert(!a.failed(k,1,9900));
    a.observe(k,1,10000,-1);assert(!a.failed(k,1,11000));
    puts("PASS group boundary, radius, reach, seam, skip flags, identity, delayed outcome and expiry");
}
