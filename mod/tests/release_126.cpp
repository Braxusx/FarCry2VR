#include "../src/common/notebook_model.h"
#include "../src/common/radio_spatial.h"
#include "../src/common/radio_exterior.h"
#include "../src/common/safehouse_sleep.h"
#include "../src/common/walk_resume.h"
#include <cassert>

int main() {
    using namespace notebook;
    const auto defaults=Defaults();
    for(auto id:{Id::Wristwatch,Id::WristwatchPosition,Id::MapAlternative}) {
        assert(PageMask(Page::Mods)&Bit(id));
        assert(!defaults[id]);
    }
    for(auto id:{Id::CheatGodMode,Id::CheatUnlimitedAmmo,Id::CheatNoGunJam,
                 Id::CheatUnlockAllWeapons,Id::CheatUnlimitedDiamonds}) {
        assert(PageMask(Page::Gameplay)&Bit(id));
        assert(!defaults[id]);
    }
    assert(PageMask(Page::Vehicles)&Bit(Id::RadioAfterExit));
    assert(!defaults[Id::RadioAfterExit]);
    using namespace fc2vr::radio;
    assert(ExteriorGain(0)==1 && ExteriorGain(35)==0);
    for(int i=3;i<35;++i)assert(ExteriorGain(float(i))>ExteriorGain(float(i+1)));
    auto direction=[](Point p){return Bearing(p,{},{1,0,0},{0,0,1});};
    assert(direction({2,0,0}).pan==1 && direction({-2,0,0}).pan==-1);
    assert(direction({0,0,-2}).rear==1);
    ExteriorRoute route;
    assert(!route.Update(true,false,true,0));          // seated: the cabin plays
    assert(route.Update(false,true,true,100));         // getting out
    assert(route.Update(false,true,true,60000));       // however long it takes
    assert(route.Update(false,false,true,60100));      // on foot
    assert(route.Update(false,true,true,61000));       // getting in, as logged: 1.2 to 1.4 s
    assert(route.Update(false,true,true,62400));
    assert(!route.Update(true,false,true,62410));      // seated again: the cabin takes over
    assert(!route.Update(false,false,false,63000));    // no radio vehicle (off, gone or destroyed)
    assert(!route.Update(false,true,false,63100));
    route={};
    assert(route.Update(false,false,true,0));
    assert(route.Update(false,true,true,1000));        // a story scene on foot
    assert(route.Update(false,true,true,1000+ShortSceneMs-1));
    assert(!route.Update(false,true,true,1000+ShortSceneMs));
    assert(route.Update(false,false,true,9000));       // plays on afterwards
    assert(route.Update(false,true,true,9100));        // and the next door is a new, short scene
    fc2vr::presentation::SafehouseSleep sleep;
    assert(!sleep.Update(0,true,false,0));
    assert(sleep.Update(500,false,false,4));
    assert(sleep.Update(5000,false,false,4));
    assert(!sleep.Update(5500,false,false,0));
    using C=fc2vr::input::WalkContext;
    for(auto start:{C::Inside,C::Outside,C::Seat}) {
        fc2vr::input::WalkResume walk;
        assert(!walk.Update(start,1,true,false));
        assert(!walk.Update(C::Animation,1,true,false));
        auto changedHand=walk;
        C end=start==C::Outside ? C::Inside : C::Outside;
        assert(walk.Update(end,1,true,true));
        assert(!changedHand.Update(end,2,true,true));
    }
}
