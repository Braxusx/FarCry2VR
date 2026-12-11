// Replay the production rim publisher with a moving seat and independently animated wrists.
#include "../src/common/motion_steering.h"
#include "../src/common/free_fingers.h"
#include <windows.h>
#include <cassert>
using namespace fc2vr::tracking;
using fc2vr::wheel::Rim;
struct M4 { float m[4][4]{}; };
static M4 Translation(float x,float y,float z) {
    M4 m;m.m[0][0]=m.m[1][1]=m.m[2][2]=m.m[3][3]=1;
    m.m[3][0]=x;m.m[3][1]=y;m.m[3][2]=z;return m;
}
static M4 Mul(const M4& a,const M4& b) {
    M4 r;
    for(int i=0;i<4;++i) for(int j=0;j<4;++j) for(int k=0;k<4;++k) r.m[i][j]+=a.m[i][k]*b.m[k][j];
    return r;
}
static void XformPt(const M4& m,const float* p,float* out) {
    for(int i=0;i<3;++i) out[i]=p[0]*m.m[0][i]+p[1]*m.m[1][i]+p[2]*m.m[2][i]+m.m[3][i];
}
static bool Inv(const M4& pose,M4& inverse) {
    inverse=Translation(-pose.m[3][0],-pose.m[3][1],-pose.m[3][2]);return true;
}
struct Bone { M4 pose;uint32_t hash=0;int parent=-1; };
struct Frame { float worldScale=1;GameBasis game;ReferenceFrame inputReference;unsigned source=0;bool leftHanded=false; };
static int g_slot[21]{};
static const float g_perm[3][3]={{1,0,0},{0,1,0},{0,0,1}};
static Vec3 Read3(const float* p){return {p[0],p[1],p[2]};}
static M4 MountBone(const Bone& b){return b.pose;}
static void HandPalmOffset(const Bone*,int,int,Vec3& out){out={};}
static bool armed=false;
static bool DriverSidearmAnimating(uintptr_t car){return car && armed;}
namespace cockpit_wheel { static float HandCorrection(uintptr_t,float){return 0;} }
namespace controls {
static Rim published;
static uintptr_t DriverSidearmSeat(){return 7;}
static void PublishWheelRim(uintptr_t,unsigned,const Rim& rim){published=rim;}
}
#define LOG(...) ((void)0)
#include "../src/arms_driver_wheel.inl"

static void CheckWheel(bool leftHanded) {
    armed=false;
    const int support=leftHanded?1:0;
    g_slot[20]=0;g_slot[12]=1;
    Bone hands[17]={{Translation(-.2f,0,0)},{Translation(.2f,0,0)}};
    const uint32_t digitNames[]={0x708401f6,0xe98d504c,0x9e8a60da,0x07e83889,0x9ee16933,0xe9e659a5,
        0x1930e6cb,0x8039b771,0xf73e87e7,0x346aedf6,0xad63bc4c,0xda648cda,0x2951af9e,0xb058fe24,0xc75fceb2};
    const uint32_t rightDigits[]={0x14869815,0x8d8fc9af,0xfa88f939,0x3e8f89d2,0xa786d868,0xd081e8fe,0x7001c5d2,0xe9089468,
        0x9e0fa4fe,0x50687415,0xc96125af,0xbe661539,0x4d53367d,0xd45a67c7,0xa35d5751};
    for(int i=0;i<15;++i)
        hands[i+2]={Translation(support?.2f:-.2f,i*.002f,-.03f),leftHanded?rightDigits[i]:digitNames[i],i%3?i+1:support};
    auto world=Translation(0,0,0),camera=world;
    M4 wrists[2];WheelGripFingers grip;Frame frame;frame.leftHanded=leftHanded;Rim rim;float correction=0;
    auto sample=[&](uintptr_t vehicle,const void* skel) {
        grip={};return SteeringRim(vehicle,skel,&frame,hands,17,world,camera,frame,rim,correction,wrists,grip);
    };
    assert(sample(7,hands));
    const auto neutral=controls::published;
    armed=true;
    hands[0].pose=Translation(.8f,1,0);hands[1].pose=Translation(.81f,1,0);
    for(int i=2;i<17;++i) hands[i].pose=Translation(.8f,.25f,0); // weapon animation opens fingers
    Rim animated;
    assert(!fc2vr::wheel::DriverRim(Read3(hands[0].pose.m[3]),Read3(hands[1].pose.m[3]),
        {1,0,0},{0,0,1},{0,1,0},animated));
    world=Translation(40,80,2);frame.game.P={40,80,2};
    assert(sample(7,hands));
    M4 shown[17]{};shown[0]=wrists[0];shown[1]=wrists[1];
    bool nativeWheel[17];std::fill_n(nativeWheel,17,true);
    assert(grip.count==17);grip.Apply(shown,17,support,nativeWheel);
    assert(nativeWheel[0] && nativeWheel[1] && !nativeWheel[16]);
    for(int i=0;i<15;++i) {
        assert(std::fabs(shown[i+2].m[3][2]-1.97f)<1e-5f);
        assert(std::fabs(shown[i+2].m[3][1]-(80+i*.002f))<1e-5f);
    }
    assert(shown[1-support].m[3][0]==wrists[1-support].m[3][0]);
    auto stable=controls::published;
    assert(std::fabs(stable.radius-neutral.radius)<.00001f);
    assert(DotProduct(Subtract(stable.center,neutral.center),Subtract(stable.center,neutral.center))<1e-8f);
    assert(std::fabs(wrists[0].m[3][0]-39.8f)<.00001f); // IK target stays on the wheel
    fc2vr::wheel::Steering steering;fc2vr::wheel::Input input;
    input.allowed=input.useRim=input.headTracked=input.tracked[0]=input.tracked[1]=true;
    input.rim=stable;input.seconds=1;input.sequence=input.generation=1;
    input.hand[0]=Add(stable.center,Scale(stable.right,-stable.radius));input.hand[1]={.7f,.2f,.5f};
    auto tick=[&](){++input.sequence;input.seconds+=1./90;return steering.Update(input);};
    tick();
    for(int grab=0;grab<2;++grab) {
        input.squeeze[0]=1;
        auto grip=tick();
        assert(grip.engaged && grip.held[0] && !grip.held[1]);
        input.hand[0]=Add(input.hand[0],Scale(stable.up,.012f));
        assert(std::fabs(tick().axis)>.005f);
        input.squeeze[0]=0;assert(!tick().engaged);
    }
    assert(!sample(8,hands) && !grip.count && !sample(7,&camera) && !grip.count);
}
int main() {
    CheckWheel(false);
    CheckWheel(true);
}
