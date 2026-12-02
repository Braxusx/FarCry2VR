// From mod: "$TC/i686-w64-mingw32-clang++" -std=c++17 -static -I src -I third_party/openxr_include tests/world_view.cpp -o build/test-world-view.exe
#include "xr.h"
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
    require(eyes.CanRenderWorld(false,false,false),"valid inferred position before the player is ready");
    eyes.poseTracked=true;
    require(eyes.CanRenderWorld(false,false,false),"tracked headset before the scene has a player body");
    require(eyes.CanRenderWorld(false,false,true),"ordinary tracked gameplay");
    require(!eyes.CanRenderWorld(false,true,false),"front menu before gameplay");
    require(eyes.CanRenderWorld(false,true,true),"paused game with a known world behind the menu");
    require(!eyes.CanRenderWorld(true,false,true),"native loading screen after tracked gameplay");
    require(!eyes.CanRenderWorld(true,false,false),"native loading screen before the player is ready");
    eyes.positionValid=false;
    require(!eyes.CanRenderWorld(false,false,false),"missing eye positions");
    eyes.positionValid=true;
    eyes.valid=false;
    require(!eyes.CanRenderWorld(false,false,false),"missing eye orientations");
    eyes.valid=true;
    eyes.shouldRender=false;
    require(!eyes.CanRenderWorld(false,false,true),"runtime requested no rendering");
    return 0;
}
