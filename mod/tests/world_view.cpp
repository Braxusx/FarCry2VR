// From mod: "$TC/i686-w64-mingw32-clang++" -std=c++17 -static -I src -I third_party/openxr_include tests/world_view.cpp -o build/test-world-view.exe
#include "xr.h"
#include "common/loading_reference.h"
#include <cstdio>
#include <cstdlib>

static void require(bool ok, const char* scenario) {
    if(!ok) {
        std::fprintf(stderr,"World view regression: %s\n",scenario);
        std::exit(1);
    }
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
    return 0;
}
