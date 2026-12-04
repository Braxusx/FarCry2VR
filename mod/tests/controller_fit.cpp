#include "../src/common/controller_alignment.h"
#include "../src/common/controller_fit.h"
#include <cassert>

int main() {
    using namespace fc2vr::controllers;
    const Alignment base{false,false,55};
    QuestPreset quest;
    auto generic=Resolve(base,quest,false,true);
    assert(generic.freePalm && generic.weaponPalm && generic.macheteRoll==55);
    assert(!Resolve(base,quest,false,false).freePalm);
    assert(Resolve(base,quest,true,true).macheteRoll==85);
    quest.automatic=false;
    assert(!Resolve(base,quest,true,true).weaponPalm);
    assert(Resolve(base,quest,false,true).weaponPalm);

    const XrPosef pinGrip{{0,0,0,1},{.10f,.07f,-.21f}};
    const XrPosef pinAim{{0,0,0,1},{.10f,.07f,-.24f}};
    const XrPosef movedGrip{{0,.70710678f,0,.70710678f},{.17f,.10f,-.24f}};
    const XrPosef movedAim{movedGrip.orientation,{.14f,.10f,-.24f}};
    FitPin left,right;
    using Event=FitPin::Event;
    assert(left.Update(true,1,1,pinGrip,pinAim)==Event::None);
    left.Update(true,0,0,pinGrip,pinAim);
    right.Update(true,0,0,pinGrip,pinAim);
    assert(left.Update(true,1,1,pinGrip,pinAim)==Event::Started && !right.held);
    assert(right.Update(true,1,1,pinGrip,pinAim)==Event::Started);
    assert(left.Update(true,1,1,movedGrip,movedAim)==Event::None && left.held);
    assert(left.Update(true,.1f,1,movedGrip,movedAim)==Event::Released && right.held);
    const auto saved=ControllerFit::Capture(movedGrip,movedAim,left.grip,left.aim);
    assert(saved.Valid());
    auto actual=movedGrip,ray=movedAim;
    saved.Apply(actual,ray);
    const auto near=[](float a,float b) {return std::fabs(a-b)<1e-5f;};
    assert(near(actual.position.x,pinGrip.position.x) && near(actual.position.y,pinGrip.position.y)
        && near(actual.position.z,pinGrip.position.z) && near(ray.orientation.w,1.f));
    assert(near(ray.position.x,pinAim.position.x) && near(ray.position.y,pinAim.position.y)
        && near(ray.position.z,pinAim.position.z));
    assert(left.Update(true,1,1,actual,ray)==Event::None);
    left.Update(true,0,0,actual,ray);
    assert(left.Update(true,1,1,actual,ray)==Event::Started);
    assert(left.Update(true,1,0,actual,ray)==Event::Released);
    auto again=ControllerFit::Capture(movedGrip,movedAim,left.grip,left.aim);
    assert(near(again.offset.z,saved.offset.z) && near(again.rotation.y,saved.rotation.y));
    // Local aim axes differ from grip axes and rotate with the controller. A
    // pitched/yawed hand fit must keep its contact but cannot steer a firearm.
    const XrQuaternionf roll{0,0,.25881905f,.96592583f};
    const XrQuaternionf pitch{.38268343f,0,0,.92387953f};
    const XrQuaternionf yaw{0,-.34202014f,0,.93969262f};
    const auto combined=Compose(pitch,roll);
    XrPosef grip{yaw,{.19f,1.28f,-.47f}};
    XrPosef aim{Compose(yaw,pitch),{.17f,1.31f,-.49f}};
    for(const auto fitRotation : {combined,pitch,yaw,roll,Conjugate(roll),XrQuaternionf{1,0,0,0},XrQuaternionf{0,0,0,1}}) {
        const ControllerFit fit{{.023f,.034f,-.016f},fitRotation,true};
        auto emptyGrip=grip,emptyAim=aim,gunGrip=grip,gunAim=aim;
        fit.Apply(emptyGrip,emptyAim);
        fit.Apply(gunGrip,gunAim,FitUse::Firearm);
        assert(near(emptyGrip.position.x,gunGrip.position.x) && near(emptyGrip.position.y,gunGrip.position.y)
            && near(emptyGrip.position.z,gunGrip.position.z));
        const auto sameBasis=[](XrQuaternionf a,XrQuaternionf b) {
            return a.x==b.x && a.y==b.y && a.z==b.z && a.w==b.w;
        };
        assert(sameBasis(gunAim.orientation,aim.orientation) && sameBasis(gunGrip.orientation,grip.orientation));
        assert(near(gunAim.position.x-gunGrip.position.x,aim.position.x-grip.position.x)
            && near(gunAim.position.y-gunGrip.position.y,aim.position.y-grip.position.y)
            && near(gunAim.position.z-gunGrip.position.z,aim.position.z-grip.position.z));
        auto rolledAim=aim,rolledGrip=grip;
        rolledAim.orientation=Compose(aim.orientation,roll);
        rolledGrip.orientation=Compose(grip.orientation,roll);
        fit.Apply(rolledGrip,rolledAim,FitUse::Firearm);
        assert(sameBasis(rolledAim.orientation,Compose(aim.orientation,roll)));
        const auto handRelative=Compose(Conjugate(aim.orientation),emptyAim.orientation);
        assert(near(handRelative.x,fitRotation.x) && near(handRelative.y,fitRotation.y)
            && near(handRelative.z,fitRotation.z) && near(handRelative.w,fitRotation.w));
    }
    auto noFitGrip=grip,noFitAim=aim;
    ControllerFit{}.Apply(noFitGrip,noFitAim,FitUse::Firearm);
    assert(near(noFitAim.orientation.w,aim.orientation.w) && near(noFitGrip.position.y,grip.position.y));
    // A hidden release must never write or rearm a hand.
    assert(right.Update(false,0,0,movedGrip,movedAim)==Event::None && !right.held);
    assert(right.Update(true,1,1,movedGrip,movedAim)==Event::None && !right.armed);
    right.Update(true,0,0,movedGrip,movedAim);
    assert(right.Update(true,1,1,movedGrip,movedAim)==Event::Started);
    auto invalid=saved;invalid.offset.x=NAN;assert(!invalid.Valid());
    invalid=saved;invalid.offset.z=.4f;assert(!invalid.Valid());
    invalid=saved;invalid.rotation.w=INFINITY;assert(!invalid.Valid());
}
