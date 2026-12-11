#include "common/freecam_motion.h"
#include <cstdio>
#include <cstdlib>
#include <limits>
using namespace fc2vr;
using namespace tracking;
static void require(bool value,const char* message){if(!value){std::fprintf(stderr,"Freecam motion: %s\n",message);std::exit(1);}}
static bool near(float a,float b){return std::fabs(a-b)<.0001f;}
static bool near(Vec3 a,Vec3 b){return near(a.x,b.x)&&near(a.y,b.y)&&near(a.z,b.z);}
int main(){
    PoseFrame native;native.game.P={12,5,1.7f};native.gameplay=native.game;native.raw=native.game;
    native.worldScale=5.f/6;native.reference.origin={.1f,1.7f,.2f};native.reference.heightOffset=.03f;
    const Vec3 head{.1f,1.7f,.2f},forward{0,0,-1};
    drone::Motion motion;require(motion.Enter(native,head,1000),"entry accepted");
    auto shown=native;motion.Apply(shown,head,forward,1010,true,{},true);
    require(near(shown.WorldPosition(head),native.WorldPosition(head)),"no view jump entering");
    require(near(shown.gameplay.P,native.gameplay.P)&&near(shown.raw.P,native.raw.P),"native gameplay and raw camera never move");
    drone::Input move;move.y=1;const auto start=motion.Eye();
    for(uint64_t t=1020;t<=2010;t+=10){shown=native;motion.Apply(shown,head,forward,t,true,move,true);}
    require(near(Subtract(motion.Eye(),start),{0,2.5f,0}),"3metres per second uses world scale once");
    const auto parked=motion.Eye();shown=native;motion.Apply(shown,head,forward,4010,true,move,true);
    require(near(motion.Eye(),parked),"pause gap cannot teleport camera");
    shown=native;motion.Apply(shown,head,forward,4020,true,move,false);
    require(near(motion.Eye(),parked),"stale controller cannot drift");
    drone::Input turn;turn.yaw=1;
    shown=native;motion.Apply(shown,head,forward,4030,true,turn,true);
    require(near(shown.WorldPosition(head),parked),"turn pivots around eyes");
    require(near(DotProduct(shown.game.R,shown.game.F),0)&&near(DotProduct(shown.game.R,shown.game.R),1),"basis remains orthonormal");
    const auto headBefore=motion.Eye();const auto oldBasis=shown.game;
    auto leaned=head;leaned.x+=.1f;shown=native;motion.Apply(shown,leaned,forward,4040,true,{},true);
    require(near(Subtract(motion.Eye(),headBefore),Scale(oldBasis.R,.1f*native.worldScale)),"physical head motion remains 6DoF");
    drone::Input speed;speed.faster=1;
    for(uint64_t t=4050;t<20000;t+=10){shown=native;motion.Apply(shown,leaned,forward,t,true,speed,true);}
    require(near(motion.Speed(),30),"speed increase clamps");
    speed.faster=0;speed.slower=1;
    for(uint64_t t=20000;t<40000;t+=10){shown=native;motion.Apply(shown,leaned,forward,t,true,speed,true);}
    require(near(motion.Speed(),.25f),"speed decrease clamps");
    motion.Leave();shown=native;motion.Apply(shown,leaned,forward,40010,true,move,true);
    require(near(shown.game.P,native.game.P),"exit returns original native camera with no saved flight displacement");
    require(drone::Axis(std::numeric_limits<float>::quiet_NaN())==0,"invalid axis neutral");
    require(motion.Enter(native,head,50000),"second flight starts from character");
    drone::Input climb;climb.up=1;const auto base=motion.Eye();
    for(uint64_t t=50010;t<=51000;t+=10){shown=native;motion.Apply(shown,head,forward,t,true,climb,true);}
    require(near(Subtract(motion.Eye(),base),{0,0,2.5f}),"right grip rises vertically");
    climb.up=0;climb.down=1;
    for(uint64_t t=51010;t<=52000;t+=10){shown=native;motion.Apply(shown,head,forward,t,true,climb,true);}
    require(near(motion.Eye(),base),"left grip descends vertically");
    drone::Input oppose;oppose.up=oppose.down=oppose.faster=oppose.slower=1;
    shown=native;motion.Apply(shown,head,forward,52010,true,oppose,true);
    require(near(motion.Eye(),base)&&near(motion.Speed(),3),"opposing grips and triggers cancel");
    const Vec3 left{head.x-.032f,head.y,head.z},right{head.x+.032f,head.y,head.z};
    const auto span=Subtract(shown.WorldPosition(right),shown.WorldPosition(left));
    require(near(std::sqrt(DotProduct(span,span)),.064f*native.worldScale),"stereo IPD retains world scale");
    std::puts("Freecam motion regressions passed");
}
