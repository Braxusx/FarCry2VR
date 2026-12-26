#include "../src/common/notebook_model.h"
#include "../src/common/prone.h"
#include "../src/common/prone_clothing.h"
#include "../src/common/gameplay_bindings.h"
#include "../src/common/body_pose.h"
#include <cassert>

int main() {
    using namespace fc2vr::prone;
    using namespace notebook;
    fc2vr::gameplay_bindings::BodyResetChord chord;
    assert(!chord.Update(true,false,true,1) && chord.phase==chord.Idle);
    assert(!chord.Update(true,true,true,100));
    assert(!chord.Update(true,true,true,1099));
    assert(chord.Update(true,true,true,1100));
    assert(!chord.Update(true,true,true,3100));
    assert(!chord.Update(false,true,true,3200));
    assert(!chord.Update(true,true,true,3300));
    assert(!chord.Update(true,false,true,4050));
    assert(!chord.Update(true,true,true,5100));
    assert(!chord.Update(false,false,true,5200));
    assert(!chord.Update(true,true,true,5300));
    assert(!chord.Update(true,true,false,6300));
    assert(!chord.Update(true,true,true,7400));
    fc2vr::tracking::BodyPoseHistory history;
    float root[16]{};
    history.Publish({},root,1,2,1);
    history.Publish({},root,1,2,2);
    assert(history.Capture().previous.valid);
    history.ClearSamples();
    assert(!history.Capture().latest.valid);
    history.Publish({},root,1,2,3);
    assert(!history.Capture().previous.valid && history.Capture().latest.sequence==3);
    unsigned draws=0, kept=0;
    DrawWithoutNeck(17319,-20,[&](unsigned count,unsigned first,int base) {
        assert(base==-20 && count%3==0);
        if(draws==0) assert(first==17319 && count==5373*3);
        else assert(first==17319+5427*3 && first+count==36468);
        ++draws;
        kept+=count;
    });
    assert(draws==2 && kept==(6383-54)*3);
    const Joint palette[]={Joint::Other,Joint::Chest,Joint::Collar,Joint::Clavicle};
    const uint16_t scarf[]={2,1,3}, sleeve[]={3,0,1}, invalid[]={1,4};
    assert(ClothingOnly(palette,4,scarf,3));
    assert(ClothingOnly(palette,4,scarf+1,1));
    assert(!ClothingOnly(palette,4,sleeve,3));
    assert(!ClothingOnly(palette,4,sleeve,1));
    assert(!ClothingOnly(palette,4,invalid,2));
    assert(!ClothingOnly(palette,4,scarf,0));
    const Joint marty[]={Joint::Chest,Joint::Collar,ShoulderJoint(0x43ec5b78),
        ShoulderJoint(0xd0c75cff),ShoulderJoint(0x1fb7f041),ShoulderJoint(0x57f85f4e),
        ShoulderJoint(0x7a8bea23),ShoulderJoint(0x2839bed0),ShoulderJoint(0xe9a0eda4)};
    const uint16_t cloth[]={0,1,2,3,4,5,6,0,0}, jacket[]={0,2,4,6,7}, arms[]={0,1,2,3,4,5,6,8};
    assert(!ClothingOnly(marty,9,cloth,9));
    assert(ProneGear(marty,9,cloth,9)==Gear::ScarfWithBandage);
    for(int i=0;i<7;++i) assert(BandageJoint(marty[i])==(i>=3 && i<=5));
    assert(ClothingOnly(marty,9,jacket,5));
    assert(!ClothingOnly(marty,9,arms,8));
    assert(!ClothingOnly(marty,9,cloth,6));
    const Joint gear[]={Joint::Pelvis,Joint::LeftThigh,Joint::RightThigh,Joint::Spine,
        Joint::Chest,Joint::Clavicle,Joint::RightClavicle,Joint::LeftUpperTwist,
        Joint::RightUpperTwist,Joint::Hand,Joint::Other};
    const uint16_t thigh[]={1,1}, harness[]={0,1,2,3,4,5,6,0}, glove[]={9,9},
        vest[]={0,1,2,3,4,5,9,7,6,9,8,0}, pants[]={0,1,2,10,9};
    assert(ProneGear(gear,11,thigh,2)==Gear::Holster);
    assert(ProneGear(gear,11,harness,8)==Gear::Holster);
    assert(ProneGear(gear,11,vest,12)==Gear::VestWithGloves);
    assert(ProneGear(gear,11,glove,2)==Gear::Keep);
    assert(ProneGear(gear,11,pants,5)==Gear::Keep);
    assert(ProneGear(gear,9,vest,12)==Gear::Keep);
    auto values=Defaults();
    for(auto id:{Id::HideBody,Id::GoingProne}) {
        assert(!values[id] && (PageMask(Page::Comfort)&Bit(id)));
        values[id]=1;
    }
    assert(Valid(values));
    Cycle cycle;
    auto press=[&](){
        const bool native=cycle.Route(true,true,true);
        assert(cycle.Route(true,false,true)==native);
        assert(!cycle.Route(false,false,true));
        return native;
    };
    Observe(1);
    assert(press() && !Active()); // feature off
    enabled=true;
    Observe(0);
    assert(press() && !Active()); // native crouch
    Observe(1);
    assert(!press() && Active());
    hideBody=true;
    assert(Active());
    View view;
    assert(view.Offset(1,true,1.12f,0)==0);
    assert(std::abs(view.Offset(1,true,1.12f,120)+.37f)<.001f);
    assert(std::abs(view.Offset(1,true,1.12f,240)+.74f)<.001f);
    assert(!press() && !Active());
    assert(view.Offset(1,false,1.12f,480)==0);
    assert(press() && !Active()); // native stand
    assert(press() && !Active()); // blocked by low ceiling
    Observe(0);
    assert(press());
    Observe(1);
    assert(!press() && Active());
    Observe(2);
    assert(!Active()); // pawn changed
    assert(!press() && Active());
    enabled=false;
    Observe(2);
    assert(!Active() && press());
    assert(view.Offset(0,true,1.12f,500)==0);
}
