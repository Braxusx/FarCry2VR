#include "common/blade_contact.h"
#include <cassert>
#include <cmath>
int main(){
 for(int kind=0;kind<=4;kind++){
    fc2vr::BladeContact edge;
    int hits=0;
    auto run=[&](double time,float x,bool fit,float speed=8){
        float h[]={x,0,0},t[]={x,.55f,0};
        return edge.Strike(time,h,t,speed,6,.2,[](auto,auto){return false;},
        [&](auto a,auto b){
            assert(std::abs(b[1]-a[1])<=.5501f);
            bool ok=false;
            if(kind==0)ok=a[0]*b[0]<0 && fabs(a[1]-.495f)<.001f;
            if(kind==1)ok=fabs(a[0])<.001f && b[1]>.54f;
            if(kind==2)ok=a[2]>.014f;
            if(kind==3)ok=a[2]<-.014f;
            if(kind==4)ok=fabs(a[2])>.016f;
            if(ok)hits++;
            return ok;
        },fit);
    };
    assert(!run(1,.1f,false));
    assert(!run(1.01,-.1f,true) && edge.probes==0);
    assert(run(1.02,.1f,true)==(kind!=4));
    if(kind==4){assert(edge.probes==14 && !hits);continue;}
    assert(hits==1);
    for(int i=1;i<=30;i++)assert(!run(1.02+.01*i,i%2?-.1f:.1f,true));
    assert(hits==1);
    assert(!run(1.33,-.1f,true,1));
    assert(run(1.34,.1f,true) && hits==2);
 }
}
