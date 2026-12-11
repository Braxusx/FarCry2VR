#include "../src/common/special_reload.h"
#include "../src/common/crossbow_loading.h"
#include <cassert>
#include <cstdio>
using namespace fc2vr::special_reload;
namespace bolt=fc2vr::crossbow_loading;

// Replay the actual rail, contact debounce, input latch and inventory transfer in
// the order used by the game tick. The second call at each timestamp simulates
// more than one native update consuming the same OpenXR publication.
static void Replay(unsigned hz) {
    Cycle cycle;
    bolt::Seating seating;
    int clip=0,reserve=2,debits=0;
    uint64_t sequence=0,now=1000;
    auto rail=bolt::Identity(),near=rail,away=rail,front=rail;front[13]=.21f;
    away[12]=.40f;
    auto frame=[&](bool grip,bool pouch,const bolt::Matrix& position,bool tracking=true) {
        ++sequence;
        now=1000+sequence*1000/hz;
        for(int visit=0;visit<2;++visit) {
            const bool held=tracking && grip && cycle.grip==Grip::Ammo;
            const auto contact=bolt::RailContact(position,rail,1.f);
            const bool seated=seating.Sample(held,contact,sequence,now);
            Input in;in.eligible=tracking;in.grip=grip;in.pouch=pouch;
            in.sequence=sequence;in.now=now;in.clip=clip;in.missing=1-clip;
            in.reserve=reserve;in.slot=seated?0:-1;
            const auto result=cycle.Step(Kind::Crossbow,in);
            if(result.transfer) {
                const int moved=Transfer(clip,1,reserve,result.transfer,
                    [&](int amount){reserve-=amount;++debits;return amount;},
                    [&](int loaded){clip=loaded;});
                if(moved)seating.CancelContact();
            }
        }
    };
    frame(false,false,away);
    frame(true,true,away);
    frame(true,false,front);
    for(unsigned i=0;i<hz/25;++i)frame(true,false,front);
    frame(true,false,near,false);
    for(unsigned i=0;i<hz/4;++i)frame(true,false,near);
    assert(!clip && reserve==2 && !debits);
    frame(false,false,away);
    frame(true,true,away);
    frame(true,false,front);
    for(unsigned i=0;i<hz/3;++i)frame(true,false,near);
    assert(clip==1 && reserve==1 && debits==1);
    clip=0;
    for(unsigned i=0;i<hz/3;++i)frame(true,true,near);
    assert(!clip && reserve==1 && debits==1);
    frame(false,false,away);
    frame(true,true,away);
    frame(true,false,front);
    for(unsigned i=0;i<hz/4;++i)frame(true,false,near);
    assert(clip==1 && reserve==0 && debits==2);
}

int main(){
 for(unsigned hz: {45u,72u,90u,120u})Replay(hz);
 Cycle c; Input in; in.eligible=true;in.missing=1;in.reserve=3;in.now=1;
 auto step=[&](bool grip,bool pouch,int slot){in.grip=grip;in.pouch=pouch;in.slot=slot;++in.sequence;++in.now;return c.Step(Kind::Crossbow,in);};
 step(false,false,-1);assert(step(true,true,-1).pickup);
 assert(c.grip==Grip::Ammo);assert(!step(true,false,-1).transfer);
 assert(step(true,false,0).transfer==1);assert(!step(true,false,0).transfer);
 step(false,false,-1);assert(step(true,true,-1).pickup);
 assert(!step(false,false,-1).transfer);assert(c.grip==Grip::Free);
 in.reserve=0;assert(!step(true,true,-1).pickup);
 in.reserve=3;in.missing=0;step(false,false,-1);assert(!step(true,true,-1).pickup);
 int debited=0,loaded=0;assert(Transfer(0,1,3,1,[&](int n){debited+=n;return n;},[&](int n){loaded=n;})==1);
 assert(debited==1&&loaded==1);assert(Transfer(1,1,3,1,[&](int){assert(false);return 0;},[&](int){assert(false);})==0);
 puts("PASS: physical bolt pickup, one insertion per grip, cancellation, empty reserve/full clip and exact ammo transfer and double-update replay at 45/72/90/120 Hz");
}
