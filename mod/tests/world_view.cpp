// From mod: "$TC/i686-w64-mingw32-clang++" -std=c++17 -static -I src -I third_party/openxr_include tests/world_view.cpp -o build/test-world-view.exe
#include "xr.h"
#include "common/loading_reference.h"
#include "common/view_comfort.h"
#include "common/weapon_recoil.h"
#include "common/body_transport.h"
#include "common/late_arm_pose.h"
#include <cstdio>
#include <cstdlib>

static void require(bool ok, const char* scenario) {
    if(!ok) {
        std::fprintf(stderr,"World view regression: %s\n",scenario);
        std::exit(1);
    }
}

static void sustainedRecoilUsesRoot() {
    using namespace fc2vr::tracking;
    ShotViewComfort comfort;
    BodyPose scene;
    scene.valid=true;
    scene.skeleton=1;
    scene.graphics=2;
    scene.root[0]=scene.root[5]=scene.root[10]=scene.root[15]=1;
    scene.nativeView.valid=true;
    scene.nativeView.pawnData=3;
    scene.nativeView.weapon=4;
    GameBasis raw;
    raw.P={0,.12f,1.67f};
    const float standingEye=raw.P.z;
    BodyPose queued;
    for(unsigned frame=1;frame<=405;++frame) {
        scene.sequence=frame;
        scene.timeMs=1000.0+frame*11.0;
        auto& native=scene.nativeView;
        native.timeMs=scene.timeMs;
        if(frame>1 && (frame-2)%8==0) {
            ++native.shotSequence;
            native.shotTimeMs=scene.timeMs-1;
        }
        // Standing M249 replay: over .10 m of gradual camera motion against
        // the pawn. Also move the actual pawn so a frozen world eye fails.
        const float steps=static_cast<float>(frame-1);
        scene.root[12]=steps*.0007f;
        raw.P={scene.root[12],.12f+steps*.00028f,standingEye+steps*.00008f};
        scene.camera=raw.P;
        const bool renderBehind=frame%32==2 || frame%32==3;
        if(renderBehind) raw.P=queued.camera;
        const auto result=comfort.Update(raw,renderBehind?queued:scene,true,&scene,scene.timeMs+1);
        if(frame>1) {
            require(result.active,"sustained fire and the queued pre-shot frame retain recoil correction");
            require(result.bodyAnchor.root && result.bodyAnchor.sequence==frame,
                "the arms follow the corrected view's current body root");
            require(std::fabs(result.basis.P.y-.12f)<.001f && std::fabs(result.basis.P.z-standingEye)<.001f,
                "long bursts cannot push the eyes relative to the player");
            require(std::fabs(result.basis.P.x-scene.root[12])<.001f,
                "native movement continues through the burst");
        }
        if(!renderBehind) queued=scene;
    }
    scene.sequence++;
    scene.timeMs+=11;
    scene.nativeView.timeMs=scene.timeMs;
    raw.P.z-=.25f;
    scene.camera=raw.P;
    require(!comfort.Update(raw,scene,true,&scene,scene.timeMs+1).active,
        "an unlabelled posture jump bypasses recoil correction");
}


// Physical head turns also turn the native pawn. The VR heading already
// subtracts that transfer. The wrist and both eyes must use it exactly once.
static void firingDuringPhysicalTurn() {
    using namespace fc2vr::tracking;
    ShotViewComfort comfort;
    BodyPose pose;
    pose.valid=pose.nativeView.valid=true;
    pose.graphics=1;pose.skeleton=2;pose.nativeView.pawnData=3;pose.nativeView.weapon=4;
    pose.root[0]=pose.root[5]=pose.root[10]=pose.root[15]=1;
    const Vec3 trackedDirection{.3f,.2f,-.93f};
    for(unsigned i=0;i<110;++i) {
        pose.sequence=i+1;
        pose.timeMs=pose.nativeView.timeMs=1000+i*11;
        const float look=-1.74f-.012f*i;
        pose.nativeView.angles[2]=pose.nativeView.angles[8]=look;
        if(i==2 || i==42) {++pose.nativeView.shotSequence;pose.nativeView.shotTimeMs=pose.timeMs-1;}
        const float kick=pose.nativeView.shotSequence ? .014f : 0;
        GameBasis raw;
        raw.P=pose.camera={-.12f*std::sin(look),.12f*std::cos(look),1.67f+kick};
        for(unsigned draw=0;draw<2;++draw) {
            // Two draws may share a skeleton sample. A stick turn or newer
            // tracking reference still owns the heading of the second draw.
            const float heading=.042f+(i>25?.53f:0.f)+draw*.008f;
            raw.F={std::cos(heading),std::sin(heading),0};
            raw.R={raw.F.y,-raw.F.x,0};
            const auto r=comfort.Update(raw,pose,true,&pose,pose.timeMs+1,true);
            const auto diff=Subtract(r.basis.Direction(trackedDirection),raw.Direction(trackedDirection));
            require(DotProduct(diff,diff)<1e-12f,"a shot or a repeated draw cannot turn controller aim with the head");
            if(i>=2) {
                require(r.active && !r.yawSuppressed,"physical turns preserve positional recoil isolation");
                require(std::fabs(r.basis.P.z-1.67f)<.001f,"the held gun cannot push the eye back through the body");
            }
        }
    }
}

static void handAndWeaponImpulse() {
    using namespace fc2vr;
    using namespace tracking;
    recoil::Pulse pulse;
    pulse.Shot(1000);
    require(pulse.At(1000)==0 && pulse.At(1015)>.49f && pulse.At(1030)==1 && pulse.At(1048)==1
        && pulse.At(1120)<1 && pulse.At(1225)==0,"the wrist rises, peaks and settles");
    const float star=recoil::Profile(0x1caea95c,launchers::Rig::None,special_reload::Kind::None,recoil::Motion::Sidearm);
    require(recoil::Pitch(star,pulse.At(1040),false,false)==5,"the Star reaches five degrees");
    for(unsigned n=1;n<70;++n) {
        const double now=1000+60*n;
        const float before=pulse.At(now);
        pulse.Shot(now);
        require(std::fabs(pulse.At(now)-before)<1e-5f && recoil::Pitch(6.f,pulse.At(now+30),false,false)<=7.f,
            "automatic fire rises from the current angle and stays bounded");
    }
    require(pulse.At(5700)==0,"the burst leaves no residual displacement");
    using recoil::Motion;
    require(recoil::ShotMotion(0x1caea95c)==Motion::Sidearm && recoil::ShotMotion(M16Key)==Motion::LongGun,
        "pistols keep their accepted motion and rifles use their own curve");
    for(auto key : {weapons::IthacaWeaponKey,special_reload::SpasHoldKey,0xc27eac88u})
        require(recoil::ShotMotion(key)==Motion::Shotgun,"each base shotgun uses the shell curve");
    require(recoil::ShotMotion(0x12345678,8)==Motion::Shotgun && recoil::ShotMotion(0x12345678,1)==Motion::LongGun,
        "a new pellet weapon is recognized from its native firing properties");

    for(auto kind : {Motion::Shotgun,Motion::LongGun}) {
        recoil::Pulse single;
        single.Shot(0,kind);
        const int peak=kind==Motion::Shotgun?62:40;
        const int end=kind==Motion::Shotgun?285:215;
        require(single.Active(0) && single.Active(end-1) && !single.Active(end) && !single.Active(-1),
            "an automatic reload can show a confirmed shot only over its own lifetime");
        require(single.At(0)==0 && single.At(peak)==1 && single.At(end)==0,"one shot reaches full tilt and rest");
        require(single.At(peak-6)<single.At(peak) && single.At(peak+12)<single.At(peak),
            "the apex has no timed hold");
        require(single.At(1)<.001f && single.At(peak)-single.At(peak-1)<.001f && single.At(end-1)<.001f,
            "the wrist eases at the beginning, at the top and at rest");
        const float ceiling=7.f/6.f;
        for(int i=1;i<=40;++i) {
            const double t=i*70;
            const float before=single.At(t,ceiling),velocity=before-single.At(t-1,ceiling);
            single.Shot(t,kind);
            require(std::fabs(single.At(t,ceiling)-before)<1e-5f &&
                std::fabs(single.At(t+1,ceiling)-before-velocity)<.002f,
                "the next shot preserves both angle and recovery velocity");
            for(int ms=0;ms<70;++ms)
                require(single.At(t+ms,ceiling)<ceiling,"automatic fire approaches its limit without clipping");
        }
        require(single.At(2800+end)==0,"long bursts settle fully");
    }
    const auto noRig=launchers::Rig::None;
    const auto noSpecial=special_reload::Kind::None;
    require(recoil::Profile(0,noRig,noSpecial,recoil::ShotMotion(0,7))==6.f &&
        recoil::Profile(0,noRig,noSpecial,recoil::ShotMotion(0,1))==3.5f,
        "the DLC shell and single-projectile patterns get distinct wrist strengths without a known hold key");
    recoil::Pulse changed;
    changed.Shot(100,Motion::Shotgun);
    changed.Shot(130,Motion::Sidearm);
    require(changed.At(130)==0,"changing motion discards the old weapon impulse");
    const Vec3 wrist{.2f,.3f,.4f},forward{0,1,0},up{1,0,0};
    presentation::Matrix kick;
    require(recoil::DrawRotation(forward,up,wrist,star,kick),"a canted gun uses its local pitch axis");
    const auto moved=presentation::arm_detail::Point(wrist,kick);
    const auto tip=presentation::arm_detail::Point(Add(wrist,Scale(forward,.3f)),kick);
    require(DotProduct(Subtract(moved,wrist),Subtract(moved,wrist))<1e-10f,"pitch keeps the firing wrist pivot fixed");
    require(std::fabs(tip.x-moved.x-.026147f)<.00001f && std::fabs(tip.z-moved.z)<.00001f,
        "a point 30 cm along the canted gun rises 26 mm at five degrees");
    float root[16]={1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1};
    float next[16]={0,1,0,0,-1,0,0,0,0,0,1,0,.035f,0,0,1};
    GameBasis view;
    view.P={0,0,1.67f};
    require(FollowOnFootBody(view,root,next,{},nullptr,0,true) && view.F.y==1 && view.F.x==0
        && view.P.x==next[12],"newer skeleton carries player translation without taking controller heading");
}

int main() {
    xr::FrameViews eyes{};
    eyes.shouldRender=true;
    eyes.valid=true;
    eyes.positionValid=true;
    eyes.views[0].pose={{0,0,0,1},{-.03f,1.6f,0}};
    eyes.views[1].pose={{0,0,0,1},{.03f,1.6f,0}};
    require(!eyes.HasTrackedHead(),"inferred eyes alone cannot authorize physical movement");
    require(eyes.HeadPose().position.x==0 && eyes.HeadPose().position.y==1.6f,
        "visual hands and eyes share a center on an inferred-only frame");
    require(eyes.CanRenderWorld(false,false,false),"valid inferred position before the player is ready");
    eyes.localHeadTracked=true;
    eyes.localHead={{0,1,0,0},{.2f,1.7f,-.1f}};
    require(eyes.HasTrackedHead(),"direct headset tracking with inferred binocular views");
    require(eyes.HeadPose().position.x==.2f && eyes.HeadPose().orientation.y==1,
        "use the independently located head for gameplay and recenter");
    eyes.poseTracked=true;
    require(eyes.HeadPose().position.x==0 && eyes.HeadPose().orientation.w==1,
        "fully tracked stereo retains its original center and axes");
    eyes.localHeadTracked=false;
    require(eyes.HasTrackedHead(),"fully tracked eyes remain sufficient for a scene reference");
    require(eyes.CanRenderWorld(false,false,false),"tracked headset before the scene has a player body");
    require(eyes.CanRenderWorld(false,false,true),"ordinary tracked gameplay");
    require(!eyes.CanRenderWorld(false,true,false),"front menu before gameplay");
    require(eyes.CanRenderWorld(false,true,true),"paused game with a known world behind the menu");
    require(!eyes.CanRenderWorld(true,false,true),"native loading screen after tracked gameplay");
    require(!eyes.CanRenderWorld(true,false,false),"native loading screen before the player is ready");
    eyes.positionValid=false;
    eyes.localHeadTracked=true;
    require(!eyes.HasTrackedHead(),"a direct headset pose cannot rescue invalid eyes for gameplay");
    require(!eyes.CanRenderWorld(false,false,false),"missing eye positions");
    eyes.positionValid=true;
    eyes.valid=false;
    require(!eyes.HasTrackedHead(),"missing binocular orientation invalidates gameplay");
    require(!eyes.CanRenderWorld(false,false,false),"missing eye orientations");
    eyes.valid=true;
    eyes.shouldRender=false;
    require(!eyes.CanRenderWorld(false,false,true),"runtime requested no rendering");

    fc2vr::tracking::LoadingReference load;
    fc2vr::tracking::BodyPose body{};
    body.valid=true; body.sequence=1; body.skeleton=1; body.graphics=2;
    body.timeMs=100;
    load.Observe(105);
    require(!load.HasCurrentPlayer(false,true,body,body.camera,110),"hands from the previous scene are retired");
    body.timeMs=110;
    require(load.HasCurrentPlayer(false,true,body,body.camera,110),"the new player's hands can be presented");
    require(!load.Ready(false,false,true,body,body.camera,110) && load.Pending(),
        "visual hands cannot rebase room-scale while the head position is inferred");
    sustainedRecoilUsesRoot();
    firingDuringPhysicalTurn();
    handAndWeaponImpulse();
    return 0;
}
