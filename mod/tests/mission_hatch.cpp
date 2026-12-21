// Standalone C++17 regression for the scripted barge interaction.
#include "../src/common/mission_hatch.h"
#include "../src/common/deck_motion.h"
#include "../src/common/barge_render.h"
#include "../src/common/walking_legs.h"
#include <cassert>
#include <cstdio>
#include <limits>
#include <initializer_list>

using namespace fc2vr::mission_hatch;

static void WaterCoverage() {
    using namespace fc2vr::barge_render;
    // Quest 3 via VDXR. Retain the whole symmetric render and both near corners.
    const Bounds visible{1.376f,1.428f}, original{1.583f*1.25f,1.785f*1.25f};
    const Bounds a=Cull(original,visible,.10f,.032f,1,0,0);
    assert(a.h>=1.583f && a.v>=1.785f && a.h<original.h && a.v<original.v);
    for (float z:{.1f, .25f, 1.f, 20.f, 90.f, 1000.f})
        for (float x:{-.032f,.032f})
            for (float edge:{-visible.h,visible.h})
                assert(std::fabs(x+edge*z)<a.h*z);
    // Very close near plane, canted displays, invalid pose and displaced eyes.
    assert(Cull(original,visible,.05f,.04f,1,0,0).h==original.h);
    for(auto r:{Cull(original,visible,.1f,.032f,.99f,0,0),
                Cull(original,visible,.1f,.032f,1,.002f,0),
                Cull(original,visible,.1f,.032f,1,0,.002f),
                Cull(original,visible,.1f,std::numeric_limits<float>::quiet_NaN(),1,0,0)})
        assert(r.h==original.h && r.v==original.v);
}

static void CrateCrossing() {
    using namespace fc2vr::deck;
    // Steam Frank. Camera XY before and after each crossing, with hatch
    // heading and origin estimated from the matching river path samples.
    struct Run {float x,y,c,s,startX,startY,endX,endY;};
    for(auto r : {Run{2926.57f,2265.51f,.773f,.634f,2925.141f,2266.055f,2918.079f,2267.083f},
                  Run{2915.84f,2273.34f,.736f,.677f,2914.409f,2273.857f,2905.723f,2276.854f}}) {
        const float root[]={r.c,r.s,0,0,-r.s,r.c,0,0,0,0,1,0,r.x,r.y,16.72f,1};
        for(int i=0;i<=100;++i) {
            const float u=i/100.f;
            const float feet[]{r.startX+(r.endX-r.startX)*u,r.startY+(r.endY-r.startY)*u,16.64f};
            const auto sample=FromTrigger(root,feet,3,100+i);
            assert(sample.view.tick);
            const float x=feet[0]-r.x,y=feet[1]-r.y;
            assert(bool(sample.Walking().tick)==(x*x+y*y<64));
        }
    }
}

static void MovingFloor() {
    using namespace fc2vr::walking;
    Planner fixed,relative;
    Input in;in.allowed=true;in.owner=1;
    Output carried{},uncompensated{};
    for(int i=0;i<540;++i) {
        const double yaw=i*.0004;
        const SurfaceFrame floor{{2943.-.023*i,2254.+.017*i,16.72,std::cos(yaw),std::sin(yaw),3,100u+unsigned(i)}};
        const float walk=i>450?(i-450)*.013f:0;
        in.seconds=i/90.;
        in.root=Add(floor.Origin(),floor.WorldVector({walk,0,1}));
        in.forward=floor.WorldVector({0,1,0});
        for(int side=0;side<2;++side) {
            in.ankle[side]=Add(floor.Origin(),floor.WorldVector({walk+(side?.12f:-.12f),0,.15f}));
            in.ground[side]={true,Subtract(in.ankle[side],{0,0,.15f}),{0,0,1}};
        }
        carried=floor.World(relative.Update(floor.Local(in)));
        uncompensated=fixed.Update(in);
        assert(carried.valid);
        if(i<=450) {
            assert(!carried.steps && carried.swinging==-1);
            assert(Length(Subtract(carried.ankle[0],in.ankle[0]))<.001f);
        }
    }
    assert(carried.steps>0 && uncompensated.steps>carried.steps);
}
int main() {
    CrateCrossing();
    MovingFloor();
    WaterCoverage();
    std::string copy;
    assert(!ManualGraph("another mission",copy));
    std::string unknown(53135,' ');
    unknown.replace(0,76,"2054386101528822739 .Out = self._type.f_101_Out; function export:f_115_Out()");
    unknown.resize(53135);
    assert(!ManualGraph(unknown,copy));
    using namespace fc2vr::deck;
    float root[16]={1,0,0,0,0,1,0,0,0,0,1,0,2943,2254,17,1};
    const float feet[]{2942,2254,16.9f};
    const auto motor=FromTrigger(root,feet,3,100);
    assert(motor.Walking().tick==100);
    assert(motor.At(3,199).Walking().tick==100);
    for(auto gap:{100,110,141,203,218,235,349}) {
        auto area=motor.At(3,100+gap);
        assert(area.view.Visible() && area.view.epoch==3);
        assert(!area.Walking().tick && !area.view.tick && area.view.x==0);
    }
    assert(!motor.At(3,450).view.Visible() && !motor.At(4,310).view.Visible());
    assert(!motor.At(3,99).view.Visible() && !Observation{}.At(0,110).view.Visible());
    Watch watch;
    assert(!watch.Continue({},3,99));
    assert(watch.Continue(motor,3,100));
    assert(watch.Continue({},3,220));
    assert(!watch.Continue({},4,221));
    assert(!watch.Continue({},3,450));
    assert(!watch.Continue({},3,50));
    auto cur=motor.view,prev=cur;
    prev.tick=89;prev.x-=.03125;
    const double identity[16]={1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1};
    float local[16]{},old[16]{};
    assert(Reproject(cur,prev,identity,identity,local,old));
    assert(local[12]==-2943 && local[13]==-2254 && old[12]==-.03125f && old[13]==0);
    assert(!Reproject(cur,cur,identity,identity,local,old));
    const auto area=motor.At(3,335).view;
    assert(!Reproject(area,prev,identity,identity,local,old));
    assert(!Reproject(cur,area,identity,identity,local,old));
    prev.epoch++;
    assert(!Reproject(cur,prev,identity,identity,local,old));
    prev.epoch--;prev.x-=10;
    assert(!Reproject(cur,prev,identity,identity,local,old));
    // Same player going forward, turning with the deck, then stepping off.
    auto at=[&](float dx,float dy,float dz=0) {
        const float p[]{root[12]+dx,root[13]+dy,root[14]+dz};
        return FromTrigger(root,p,3,101);
    };
    assert(at(0,7.99f).Walking().tick && !at(0,8).Walking().tick);
    assert(at(0,8).view.tick && at(-2,22).view.tick && !at(-2,22).Walking().tick);
    assert(!at(-6.5f,10).view.tick && !at(-5.6f,-10).view.tick);
    assert(!at(5,12).view.tick && !at(0,-9).view.tick && !at(0,25).view.tick);
    assert(!at(0,12,-.7f).view.tick && !at(0,12,.7f).view.tick);
    root[0]=root[5]=0;root[1]=1;root[4]=-1;
    assert(at(-16,1).view.tick && !at(0,16).view.tick && !at(-16,1).Walking().tick);
    root[14]=30;
    assert(!FromTrigger(root,feet,3,100).view.tick);
    static_assert(Trigger==0x1c82a546552003d3ull);
    const float pivot[]{2943.27f,2253.64f,16.72f};
    const float standing[]{2942.27f,2254.13f,18.31f};
    const float crouching[]{2942.62f,2254.20f,17.63f};
    const float down[]{.547f,.116f,-.829f};
    const float level[]{1.f,0.f,0.f}, away[]{-.547f,-.116f,-.829f};
    const float straightDown[]{0.f,0.f,-1.f}, above[]{2943.27f,2253.64f,21.f};
    float angles[3]{};
    for (const float* eye : {standing,crouching}) {
        assert(OnDeckOpening(eye,down,pivot));
        assert(LookAngles(eye,down,pivot,angles));
        const float distance=(pivot[2]-eye[2])/std::tan(angles[0]);
        assert(std::abs(eye[0]-distance*std::sin(angles[2])-pivot[0])<.001f);
        assert(std::abs(eye[1]+distance*std::cos(angles[2])-pivot[1])<.001f);
        assert(angles[1]==0.f);
        assert(!OnDeckOpening(eye,level,pivot));
        assert(!OnDeckOpening(eye,away,pivot));
        assert(LookAngles(eye,away,pivot,angles));
        assert(std::abs(angles[2]-std::atan2(-away[0],away[1]))<.0001f);
    }
    assert(!OnDeckOpening(above,straightDown,pivot));
    assert(!OnDeckOpening(pivot,straightDown,standing));
    assert(LookAngles(standing,straightDown,pivot,angles) && std::isfinite(angles[0]));
    const float invalid[]{0.f,0.f,std::numeric_limits<float>::quiet_NaN()};
    const float zero[3]{};
    assert(!LookAngles(standing,invalid,pivot,angles));
    assert(!LookAngles(standing,zero,pivot,angles));
    assert(!LookAngles(invalid,level,pivot,angles));
    assert(!LookAngles(standing,level,invalid,angles));
    std::puts("Mission hatch gaze checks passed");
}
