#include "freecam.h"
#include <cstdio>
#include <cstdlib>
static void require(bool v,const char* message){if(!v){std::fprintf(stderr,"Freecam runtime: %s\n",message);std::exit(1);}}
int main(){
    freecam::Configure({});
    freecam::RequestToggle();
    require(!freecam::Enabled()&&!freecam::Pending()&&!freecam::BlocksGameplay(),"default startup ignores the chord");
    freecam::Config enabled;
    enabled.enabled=true;
    freecam::Configure(enabled);
    require(!freecam::Active()&&!freecam::Pending()&&!freecam::BlocksGameplay(),"initial gameplay enabled");
    freecam::RequestToggle();require(freecam::Requested()&&freecam::Pending()&&freecam::BlocksGameplay(),"pending entry blocks synchronously");
    require(freecam::TakeToggleRequest()&&!freecam::Requested()&&freecam::Pending()&&freecam::BlocksGameplay(),"consumed transition remains observable and blocks native tick");
    freecam::SetInputCaptured(true);
    freecam::SetInputCaptured(false);
    require(freecam::Pending()&&freecam::BlocksGameplay(),"releasing captured controls during deferred entry cannot resume gameplay");
    require(!freecam::TakeToggleRequest()&&freecam::Pending()&&freecam::BlocksGameplay(),"retry without a new request preserves transition ownership");
    freecam::FinishToggle();require(!freecam::Pending()&&!freecam::BlocksGameplay(),"rejected entry releases transition owner");
    freecam::RequestToggle();require(freecam::TakeToggleRequest(),"second entry request");
    fc2vr::tracking::PoseFrame native;native.game.P={1,2,1.7f};native.gameplay=native.game;
    freecam::Enter(native,{0,0,0},1000);freecam::FinishToggle();
    require(freecam::Active()&&!freecam::Pending()&&freecam::BlocksGameplay(),"active mode captures gameplay after transition completes");
    freecam::SetInputCaptured(false);require(freecam::BlocksGameplay(),"flight never releases normal player input when capture flag clears");
    freecam::Input movement;movement.valid=true;movement.tick=1000;movement.moveY=1;freecam::SubmitInput(movement);
    auto shown=native;freecam::Apply(shown,{0,0,0},{0,0,-1},1010,true);
    require(shown.game.P.y>2&&shown.gameplay.P.y==2,"only rendered camera moves");
    freecam::SetInputCaptured(true);freecam::RequestToggle();require(freecam::TakeToggleRequest(),"exit request consumed");
    freecam::Leave();require(!freecam::Active()&&freecam::Pending()&&freecam::BlocksGameplay(),"exit keeps transition and release guard");
    freecam::FinishToggle();require(!freecam::Pending()&&freecam::BlocksGameplay(),"held inputs remain captured after completed exit");
    freecam::SetInputCaptured(false);require(!freecam::BlocksGameplay(),"neutral input resumes gameplay");
    freecam::RequestToggle();freecam::Leave();require(!freecam::Requested()&&!freecam::Pending()&&!freecam::BlocksGameplay(),"loading cancels a request before render consumes it");
    freecam::SetInputCaptured(true);freecam::RequestToggle();require(freecam::TakeToggleRequest(),"deferred loading cancellation setup");
    freecam::Leave();
    require(!freecam::Requested()&&freecam::Pending()&&freecam::BlocksGameplay(),"loading cancellation retains consumed transition until explicitly finished");
    freecam::FinishToggle();
    require(!freecam::Pending()&&freecam::BlocksGameplay(),"cancelled deferred entry preserves held-input release guard");
    freecam::SetInputCaptured(false);require(!freecam::BlocksGameplay(),"cancelled deferred entry resumes only after release");
    freecam::Config disabled;disabled.enabled=false;freecam::Configure(disabled);freecam::RequestToggle();
    require(!freecam::Enabled()&&!freecam::Requested()&&!freecam::Pending(),"disabled feature cannot queue entry");
    std::puts("Freecam runtime transitions passed");
}
