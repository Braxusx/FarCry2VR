// Offline replay of the same pedal/gesture state machine used by the driver pad hook.
#include "../src/common/driving_sidearm.h"
#include "../src/common/motion_steering.h"
#include "../src/common/driver_seat_view.h"
#include "../src/common/vr_tutorial.h"
#include <cassert>
#include <cstdio>
#include <limits>
using namespace fc2vr::driving_sidearm;

struct Drive {
    Input pad;
    Sample s{};
    double dt;
    explicit Drive(int hz=90):dt(1./hz) {
        s.vehicle=1;s.seconds=1;s.allowed=s.tracked=s.speedValid=true;s.speed=12;
        Tick();
    }
    Output Tick(){s.seconds+=dt;return pad.Update(s);}
    Output Draw(float trigger=0) {s.hip=true;s.grip=1;s.trigger=trigger;return Tick();}
};
static void Handoff() {
    Drive d;
    assert(!d.Tick().overridePedal);
    d.s.grip=1;assert(!d.Tick().actions); // right rim grip
    d.s.grip=0;d.Tick();
    auto out=d.Draw(1);
    assert((out.actions&Held) && !(out.actions&Fire) && out.holdingSpeed && out.pedal<.5f);
    assert(!(d.Tick().actions&Fire)); // accelerator stays a held input through draw
    d.s.trigger=0;assert(d.Tick().actions&TriggerNeutral);
    d.s.hip=false;d.s.trigger=1;assert(d.Tick().actions&Fire);
    d.s.reload=true;assert(d.Tick().actions&Reload);
    d.s.grip=0;out=d.Tick();
    assert(!out.actions && out.overridePedal && !out.pedal);
    assert(d.Tick().overridePedal);
    d.s.tracked=false;d.s.trigger=0;assert(d.Tick().overridePedal);
    d.s.tracked=true;d.s.trigger=0;assert(!d.Tick().overridePedal);
    d.s.trigger=1;assert(!d.Tick().overridePedal);
}
static void Cancel() {
    for(unsigned caseNo=0;caseNo<10;++caseNo) {
        Drive d;assert(d.Draw().holdingSpeed);
        switch(caseNo) {
            case 0: d.s.brake=.5f;break;
            case 1: d.s.handbrake=true;break;
            case 2: d.s.speed=-1;break;
            case 3: d.s.speed=9;break; // fast impact, still above stall threshold
            case 4: d.s.speedValid=false;break;
            case 5: d.s.tracked=false;break;
            case 6: d.s.vehicle=2;break;
            case 7: d.s.seconds+=1;break; // head tracking or menu gap
            case 8: d.s.allowed=false;break;
            case 9: d.s.speed=std::numeric_limits<float>::quiet_NaN();break;
        }
        auto out=d.Tick();assert(!out.holdingSpeed && out.pedal==0);
        if(caseNo>=5 && caseNo<=8) assert(!out.actions);
        d.s.brake=0;d.s.handbrake=false;d.s.speedValid=true;d.s.tracked=d.s.allowed=true;d.s.speed=12;
        assert(!d.Tick().holdingSpeed); // no automatic restart after brake or interruption
    }
    Drive parked;parked.s.speed=0;auto gun=parked.Draw();
    assert((gun.actions&Held) && !gun.pedal && !gun.holdingSpeed);
    Drive reverse;reverse.s.speed=-8;assert(!reverse.Draw().holdingSpeed);
    Drive scheme;scheme.s.grip=1;scheme.s.hip=true;scheme.s.allowed=false;
    assert(!scheme.Tick().actions && !scheme.Tick().overridePedal);
}
static void SpeedLoop(int hz,float initial,float accelerator) {
    Drive d(hz);d.s.speed=initial;float speed=initial;
    auto out=d.Draw(accelerator);assert(out.holdingSpeed);
    for(int frame=0;frame<hz*35;++frame) {
        const double t=frame*d.dt;
        const float grade=t>=8 && t<18 ? .65f : 0;
        // A modest resistance increase simulates an incline; no velocities
        // are set by the controller. All simulated motion is from the pedals.
        const float resistance=.28f+.025f*speed+grade;
        speed+=(5.f*out.pedal-resistance)*float(d.dt);
        d.s.speed=speed;d.s.trigger=(frame/hz)%2==0?1.f:0.f;
        out=d.Tick();assert(out.holdingSpeed && (out.actions&Held));
        assert(std::fabs(speed-initial)<1.f);
        if(frame==hz*17 || frame==hz*34)assert(std::fabs(speed-initial)<.12f);
    }
    std::printf("%3d Hz, draw at %.1f m/s, final %.3f m/s\n",hz,initial,speed);
}
static void LeftWheel() {
    namespace wheel=fc2vr::wheel;
    wheel::Steering steering;wheel::Input in{};
    in.allowed=in.headTracked=in.tracked[0]=in.tracked[1]=true;
    in.generation=in.handGeneration[0]=in.handGeneration[1]=1;
    in.sequence=1;in.seconds=1;in.head={0,1.6f,0};in.hand[0]={-.2f,1.2f,-.4f};in.hand[1]={.2f,1.2f,-.4f};
    steering.Update(in);
    ++in.sequence;in.seconds+=1./90;in.squeeze[0]=in.squeeze[1]=1;
    assert(steering.Update(in).engaged);
    ++in.sequence;in.seconds+=1./90;in.squeeze[1]=0;
    auto out=steering.Update(in);
    assert(out.engaged && out.held[0] && !out.held[1]);
    for(int i=1;i<=12;++i) {
        ++in.sequence;in.seconds+=1./90;
        const float angle=i*.02f;
        in.hand[0]={-.2f*std::cos(angle),1.2f+.2f*std::sin(angle),-.4f};
        in.hand[1]={.65f,1.5f,-.35f};out=steering.Update(in);
        assert(out.engaged && out.held[0] && !out.held[1]);
    }
    assert(std::fabs(out.axis)>.01f);
}
static void SeatedCamera() {
    using namespace fc2vr::tracking;
    BodyPoseHistory history;
    NativeViewSample state;
    state.driverSeat=7;
    std::array<float,16> root{1,0,0,0,0,1,0,0,0,0,1,0,100,200,3,1};
    const Vec3 driving{100.25f,200.1f,4};
    history.Publish(driving,root.data(),1,2,100,state);
    root[12]+=.1f;
    history.Publish({100.35f,200.1f,4},root.data(),1,2,111,state);
    DriverSeatView view;
    GameBasis eye;eye.P=driving;eye.F={.8f,.6f,0};BodyAnchor anchor{};
    auto poses=history.Capture();
    assert(!view.Update(7,false,poses,poses.previous,112,driving,eye,anchor));
    // Turn and travel while the weapon animation moves the native eye up and back.
    state.driverSidearmAnimation=true;
    state.driverCameraForward={0,1,0};
    root={0,1,0,0,-1,0,0,0,0,0,1,0,102,202,3,1};
    const Vec3 expected{101.9f,202.25f,4};
    const Vec3 animated{101.9f,202.16f,4.04f};
    history.Publish(animated,root.data(),1,2,122,state);
    root[12]+=.15f;
    history.Publish({animated.x+.15f,animated.y,animated.z},root.data(),1,2,133,state);
    poses=history.Capture();
    for(bool exact:{false,true}) {
        eye.P=animated;eye.F={0,1,0};
        assert(view.Update(7,true,poses,exact?poses.previous:BodyPose{},134,animated,eye,anchor));
        const auto d=Subtract(eye.P,expected);
        assert(DotProduct(d,d)<1e-8f && anchor.followSeat && anchor.driverSeatEye && anchor.sequence==poses.previous.sequence);
        assert(std::fabs(eye.F.x+.6f)<1e-5f && std::fabs(eye.F.y-.8f)<1e-5f);
        assert(eye.R.x==eye.F.y && eye.R.y==-eye.F.x);
        GameBasis handFrame=eye;
        assert(FollowVehicleSeat(handFrame,anchor.transform.data(),poses.latest.root.data(),{1,0,0},0,anchor.driverSeatEye));
        assert(std::fabs(handFrame.F.y-.8f)<1e-5f && std::fabs(handFrame.P.x-eye.P.x-.15f)<.0001f);
    }
    const Vec3 distant{animated.x+9,animated.y,animated.z};
    eye.P=distant;
    assert(!view.Update(7,true,poses,{},134,distant,eye,anchor) && eye.P.x==distant.x);
    assert(!view.Update(7,true,poses,{},500,animated,eye,anchor));
    assert(!view.Update(8,true,poses,{},134,animated,eye,anchor));
}
// The render thread can consume a different scene phase each frame, or one
// between two worker ticks. The dashboard and hand should share one seat in both cases.
static void MovingCamera(int hz,float speed) {
    using namespace fc2vr::tracking;
    const double dt=1./hz;
    auto chassis=[&](double tick) {
        const float t=float(tick*dt),a=.65f*t,c=std::cos(a),s=std::sin(a);
        return std::array<float,16>{c,s,0,0,-s,c,0,0,0,0,1,0,
            2200.f+speed*t,2800.f+.3f*t,32.f+.05f*std::sin(t),1};
    };
    const std::array<double,3> driving{.20,.10,.95},gunEye{.20,.01,1.01};
    auto raw=[&](double tick,bool drawn) {
        const auto root=chassis(tick);const float a=float(.65*tick*dt)+(drawn?.17f:0.f);
        GameBasis camera;camera.P=WorldSeatEye(drawn?gunEye:driving,root.data());
        camera.F={-std::sin(a),std::cos(a),0};camera.R={camera.F.y,-camera.F.x,0};return camera;
    };
    auto near=[](Vec3 a,Vec3 b) {auto d=Subtract(a,b);return DotProduct(d,d)<.001f*.001f;};
    DriverSeatView view;BodyPoseHistory history;BodyAnchor anchor;
    NativeViewSample state;state.driverSeat=7;
    for(int tick=0;tick<160;++tick) {
        const bool drawn=tick>=12;
        const auto root=chassis(tick);const auto worker=raw(tick,drawn);
        state.driverCameraForward=worker.F;state.driverSidearmAnimation=drawn;
        history.Publish(worker.P,root.data(),1,2,tick*dt*1000,state);
        const auto samples=history.Capture();
        // Include exact matches, fractional frames, and frames newer than the last worker sample.
        const double offsets[]={0,2.25,1,.5,3.5,-.4,2,1.75};
        const double scene=tick-(tick<17?0:offsets[tick%8]);
        auto camera=raw(scene,drawn);const auto native=camera.P;
        const double now=tick*dt*1000+1;
        const auto match=samples.MatchCamera(native,now);
        const bool used=view.Update(7,drawn,samples,match,now,native,camera,anchor);
        assert(used==drawn);
        if(!used)continue;
        const auto expected=raw(scene,false);
        assert(near(camera.P,expected.P) && near(camera.F,expected.F));
        assert(near(anchor.position,{chassis(scene)[12],chassis(scene)[13],chassis(scene)[14]}));
        auto hands=camera;
        const Vec3 step=Subtract({root[12],root[13],root[14]},anchor.position);
        const bool moved=FollowVehicleSeat(hands,anchor.transform.data(),root.data(),worker.F,0,true);
        if(DotProduct(step,step)>=1.5f*1.5f) assert(!moved && near(hands.P,camera.P));
        else assert(moved && near(hands.P,raw(tick,false).P) && near(hands.F,raw(tick,false).F));
    }
}
static void ParkedDrawThenDrive() {
    using namespace fc2vr::tracking;
    DriverSeatView view;BodyPoseHistory history;BodyAnchor anchor;
    NativeViewSample state;state.driverSeat=7;
    std::array<float,16> root{1,0,0,0,0,1,0,0,0,0,1,0,100,200,3,1};
    GameBasis camera;camera.P={100,200,4};
    history.Publish(camera.P,root.data(),1,2,10,state);
    auto poses=history.Capture();
    assert(!view.Update(7,false,poses,poses.latest,11,camera.P,camera,anchor));
    state.driverSidearmAnimation=true;state.driverCameraForward={0,1,0};
    const Vec3 animatedBone{100,200.05f,4.02f},rendered{100.01f,200.08f,4.04f};
    const Vec3 turned{std::sin(.17f),std::cos(.17f),0};
    history.Publish(animatedBone,root.data(),1,2,21,state);
    poses=history.Capture();camera.P=rendered;camera.F=turned;
    assert(view.Update(7,true,poses,{},22,rendered,camera,anchor));
    assert(std::fabs(camera.P.y-200)<1e-5f && std::fabs(camera.F.x)<1e-5f);
    for(int i=1;i<=8;++i) {
        root[13]+=.25f;
        history.Publish(Add(animatedBone,{0,.25f*i,0}),root.data(),1,2,21+11*i,state);
        poses=history.Capture();
        const float renderTravel=.25f*i-(i%2?.12f:.30f);
        const auto native=Add(rendered,{0,renderTravel,0});
        camera.F=turned;camera.P=native;
        assert(view.Update(7,true,poses,{},22+11*i,native,camera,anchor));
        assert(std::fabs(camera.P.y-(200+renderTravel))<.0001f && std::fabs(camera.F.x)<1e-5f);
        assert(std::fabs(anchor.position.y-camera.P.y)<.0001f);
    }
}
static void SidearmLesson() {
    using namespace fc2vr::tutorial;
    Settings s;
    for(bool steering:{false,true}) for(bool manual:{false,true}) {
        s.steering=steering;s.manualPistol=manual;
        const auto card=Instructions(Lesson::DriverSidearm,s);
        assert(card.text.find(manual?L"B ejects":L"B reloads")!=std::wstring::npos);
        assert(card.text.find(steering?L"wheel":L"stick")!=std::wstring::npos);
        assert(card.text.find(L"hip")!=std::wstring::npos && card.text.find(L"holster")!=std::wstring::npos);
    }
    Session session{};
    session.shown=uint64_t(1)<<unsigned(Lesson::Steering);
    assert(session.Update(100,true,{Lesson::DriverSidearm})==Lesson::DriverSidearm);
    IntroTiming timing;
    assert(!timing.Readable(Lesson::DriverSidearm,100));
    assert(timing.Readable(Lesson::DriverSidearm,2700) && session.Presented(Lesson::DriverSidearm));
    assert(session.Update(13500,true,{Lesson::DriverSidearm})==Lesson::None);
}
static void QuadHandoff() {
    using namespace fc2vr::tracking;
    QuadSidearmHeading heading;
    BodyPose pose{};
    pose.sequence=pose.skeleton=pose.graphics=1;
    pose.valid=true;pose.nativeView.driverSeat=7;
    GameBasis eye;
    auto sample=[&](double now,bool drawn,float chassis,float look) {
        pose.timeMs=now;pose.root[4]=std::cos(chassis);pose.root[5]=std::sin(chassis);
        eye.F={std::cos(look),std::sin(look),0};
        eye.P={float(now),1,2};
        heading.Update(7,drawn,pose,now,eye);
        assert(eye.P.x==float(now));
        return std::atan2(eye.F.y,eye.F.x);
    };
    sample(10,false,0,0);
    assert(std::fabs(sample(21,true,.04f,.58f)-.04f)<.021f);
    assert(std::fabs(sample(32,true,.08f,.08f)-.08f)<.001f);
    assert(std::fabs(sample(43,false,.12f,-.41f)-.12f)<.021f);
    for(int i=0;i<12;++i)
        assert(std::fabs(sample(54+i*11,true,.12f,.66f)-.12f)<.021f);
    pose.skeleton=2;
    assert(std::fabs(sample(186,true,0,1)-1)<.001f);
    assert(std::fabs(sample(400,false,0,-1)+1)<.001f);
}

int main() {
    QuadHandoff();
    Handoff();Cancel();LeftWheel();SeatedCamera();ParkedDrawThenDrive();SidearmLesson();
    for(int hz:{45,72,90,120}) for(float speed:{5.f,15.f,24.f}) MovingCamera(hz,speed);
    for(int hz:{45,72,90,120}) {SpeedLoop(hz,5,0);SpeedLoop(hz,14,.45f);SpeedLoop(hz,28,1);}
    std::puts("Driver gun draw/fire/holster, neutral recovery, retained steering and active speed feedback passed.");
}
