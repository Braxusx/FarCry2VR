// Replay the driver's native graph adapter and its actual Win32 telemetry reads.
#include "../src/common/driving_sidearm.h"
#include "../src/common/dunia_name.h"
#include "../src/common/weapon_identity.h"
#include <windows.h>
#include <array>
#include <atomic>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <limits>
#include <vector>

struct NativeSteeringOwner { uintptr_t havok; };
#include "../src/controls_driver_speed.inl"

static std::vector<uint32_t> events;
static int pawnStorage,weapons[2];
static void* g_pawn=&pawnStorage;
static void* g_curWeapon=&weapons[0];
static void* g_shotWeapon=g_curWeapon;
static unsigned g_shotSource=1;
static bool g_shotValid=true,g_shotSynth=false,reloading=false,secondary=true,current=true;
static uintptr_t car=1;
static unsigned actions=0;
static fc2vr::weapons::Identity equipped{reinterpret_cast<uintptr_t>(g_curWeapon),fc2vr::weapons::Kind::Other};
static void Lock() {}
static void Unlock() {}
static bool DriverHasSecondary(void*,uintptr_t) { return secondary; }
static auto EquippedWeapon() { return equipped; }
static bool manual=false,canFire=true;
static unsigned ejects=0;
static bool PistolReloadButton(){if(manual) ++ejects;return manual;}
static uint8_t FilterManualPistolTrigger(uint8_t trigger){return manual && !canFire ? 0 : trigger;}
static bool ReloadActive() { return reloading; }
static void PawnPost(uint32_t event) { events.push_back(event); }
namespace xr { static bool InputCurrent(unsigned,int hand) { return hand==1 && current; } }
namespace controls {
static uintptr_t DriverSidearmSeat() { return car; }
static unsigned DriverSidearmInput(void* pawn,uintptr_t& vehicle) {
    vehicle=pawn==g_pawn && actions ? car : 0;
    return vehicle ? actions : 0;
}
}
#define LOG(...) ((void)0)
#include "../src/arms_driver_sidearm.inl"

static void Frame(unsigned next,std::initializer_list<const char*> expected={},bool allowed=true) {
    events.clear(); actions=next;
    DriverSidearmTick(g_pawn,allowed);
    assert(events.size()==expected.size());
    size_t i=0;
    for(const char* name:expected) assert(events[i++]==fc2vr::dunia::Crc(name));
}
static void Graph() {
    using namespace fc2vr::driving_sidearm;
    Frame(0);
    Frame(Held|Fire,{"vr_driver_draw"}); // throttle was already held
    assert(DriverSidearmAnimating(car) && !DriverSidearmAnimating(car+1));
    Frame(Held|Fire);
    Frame(Held|TriggerNeutral);
    Frame(Held|Fire,{"startshooting"});
    Frame(Held|Fire);
    g_shotSynth=true;Frame(Held|Fire,{"stopshooting"});
    g_shotSynth=false;Frame(Held|Fire);
    Frame(Held|TriggerNeutral);
    Frame(Held|Fire,{"startshooting"});
    Frame(Held|Reload|Fire,{"stopshooting","reload"});
    Frame(Held|Reload|Fire);
    reloading=true;Frame(Held|TriggerNeutral);
    reloading=false;Frame(Held|Fire);
    Frame(Held|TriggerNeutral);
    secondary=false;Frame(Held|Fire);
    secondary=true;Frame(Held|Fire);
    Frame(Held|TriggerNeutral);
    Frame(Held|Fire,{"startshooting"});
    current=false;Frame(Held|Fire,{"stopshooting"});
    current=true;Frame(Held|Fire);
    Frame(Held|TriggerNeutral);
    Frame(Held|Fire,{"startshooting"});
    g_shotWeapon=g_curWeapon=&weapons[1];
    equipped.owner=reinterpret_cast<uintptr_t>(g_curWeapon);
    Frame(Held|Fire,{"stopshooting"});
    Frame(Held|Fire);
    Frame(Held|TriggerNeutral);
    Frame(Held|Fire,{"startshooting"});
    Frame(Held|Fire,{"stopshooting","vr_driver_holster"},false);
    Frame(0);
    Frame(Held|TriggerNeutral,{"vr_driver_draw"});
    Frame(Held|Fire,{"startshooting"});
    manual=true;Frame(Held|Reload,{"stopshooting"});Frame(Held|Reload);
    assert(ejects==1);canFire=false;
    Frame(Held|TriggerNeutral);Frame(Held|Fire); // ejected or empty
    canFire=true;Frame(Held|Fire); // a blocked squeeze cannot become a delayed shot
    Frame(Held|TriggerNeutral);Frame(Held|Fire,{"startshooting"});manual=false;
    ++car;Frame(Held|Fire,{"stopshooting","vr_driver_holster","vr_driver_draw"});
    assert(DriverSidearmAnimating(car) && !DriverSidearmAnimating(car-1));
    Frame(Held|Fire);
    equipped.kind=fc2vr::weapons::Kind::Ied;Frame(Held|TriggerNeutral);Frame(Held|Fire);
    equipped.kind=fc2vr::weapons::Kind::Other;Frame(Held|Fire);
    equipped.owner=reinterpret_cast<uintptr_t>(&weapons[0]);Frame(Held|TriggerNeutral);Frame(Held|Fire);
    Frame(0,{"vr_driver_holster"});
    int replacementPawn=0;g_pawn=&replacementPawn;Frame(0);
    assert(!DriverSidearmAnimating(car));
}
static void Motion() {
    alignas(16) std::array<unsigned char,0x40> chassis{};
    alignas(16) std::array<unsigned char,0x200> body{};
    alignas(16) std::array<unsigned char,0x80> entity{};
    const uintptr_t entityAddress=reinterpret_cast<uintptr_t>(entity.data());
    const uintptr_t bodyAddress=reinterpret_cast<uintptr_t>(body.data());
    const NativeSteeringOwner owner{reinterpret_cast<uintptr_t>(chassis.data())};
    std::memcpy(chassis.data()+0x18,&bodyAddress,sizeof bodyAddress);
    float axes[8]{0,1,0,0,0,0,1,0};
    auto setAxes=[&] { std::memcpy(entity.data()+0x40,axes,sizeof axes); };
    setAxes();
    float speed=0;
    auto sample=[&](float lateral,float forward,float up) {
        const float velocity[4]{lateral,forward,up,0};
        std::memcpy(body.data()+0x1a0,velocity,sizeof velocity);
        return ReadDriverRoadSpeed(owner,entityAddress,speed);
    };
    assert(sample(3,12,2) && speed==12);
    assert(sample(2,-4,1) && speed==-4);
    assert(sample(12,0,0) && speed==0);
    axes[0]=1; axes[1]=0;setAxes();
    assert(sample(10,7,0) && speed==10);
    axes[6]=0;setAxes();assert(!sample(1,1,1));
    axes[6]=1;axes[0]=5;setAxes();assert(!sample(1,1,1));
    axes[0]=1;setAxes();
    assert(!sample(0,std::numeric_limits<float>::quiet_NaN(),0));
    assert(!sample(0,101,0));
    assert(!ReadDriverRoadSpeed({0},entityAddress,speed));
    assert(!ReadDriverRoadSpeed({1},entityAddress,speed));
    assert(!ReadDriverRoadSpeed(owner,1,speed));
    uintptr_t lostBody=0;
    std::memcpy(chassis.data()+0x18,&lostBody,sizeof lostBody);
    assert(!ReadDriverRoadSpeed(owner,entityAddress,speed));
}
int main() {
    Motion();Graph();
    std::puts("Driver sidearm native event, weapon ownership and signed road-speed fixtures passed");
}
