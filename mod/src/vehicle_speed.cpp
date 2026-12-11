#include "vehicle_speed.h"
#include "vehicle_player.h"
#include "vehicle_physics_image.h"
#include "log.h"
#include <atomic>
#include <cmath>
#include <cstring>

namespace vehicle_speed {
namespace {
constexpr float Factor=1.3f;
vehicle_physics::Image image;
using vehicle_physics::Read;
struct Layout {
    uintptr_t ratio, engine, aero, mass;
    uintptr_t transmissionVt, engineVt, aeroVt;
    uintptr_t baseEngine, baseAero, baseAeroCtor, drag, lift;
    uintptr_t ctor, allocation, sizeLoad, allocator;
    uintptr_t ten, negative, zero;
};
constexpr Layout Gog{
    0xbe7250,0x4ba9e0,0x4ba890,0xb47920, 0xe779b4,0xddf7c0,0xddf7a0,
    0xbe95c0,0xbe9370,0xbe9310,0xbe9340,0xbe92e0, 0x4ba870,0x49f04f,0x49ef71,0xae18b0,
    0xe508a0,0xd86a24,0xd8389c
};
constexpr Layout Steam{
    0xbf8550,0x4c8100,0x4c7fb0,0xb58b60, 0xf00384,0xe67ab0,0xe67a90,
    0xbfa8c0,0xbfa670,0xbfa610,0xbfa640,0xbfa5e0, 0x4c7f90,0x4acc3f,0x4acb61,0xaf2ba0,
    0xed67e4,0xe0cc4c,0xe09a9c
};
const Layout* layout=nullptr;
using RatioFn=float(__fastcall*)(void*,void*,void*,const void*);
using EngineFn=void(__fastcall*)(void*,void*,float,void*,const void*,const void*,float*);
using AeroFn=void(__fastcall*)(void*,void*,float,void*,float*);
using MassFn=float(__fastcall*)(void*,void*);
void *originalRatio=nullptr,*originalEngine=nullptr,*originalAero=nullptr;

float nativeLimit=0;
bool attempted=false;
std::atomic<bool> ready{false},enabled{false};
SRWLOCK installLock=SRWLOCK_INIT;

bool Verify() {
    const uint8_t ratio[]={0x8b,0x44,0x24,0x08,0x80,0x78,0x0d,0,0x74,0x1b,0xd9,0x41,0x18,0xd9,0xe0};
    const uint8_t ratioForward[]={0x0f,0xbe,0x40,0x0e,0x8b,0x51,0x1c,0xd9,0x04,0x82,0xd9,0x5c,0x24,0x08,
        0xd9,0x41,0x10,0xd8,0x4c,0x24,0x08,0xd9,0x5c,0x24,0x08,0xd9,0x44,0x24,0x08,0xc2,0x08,0};
    const uint8_t engine[]={0x8b,0x44,0x24,0x10,0xf3,0x0f,0x10,0};
    const uint8_t engineCall[]={0xf3,0x0f,0x11,0x41,0x30};
    const uint8_t aero[]={0x55,0x8b,0xec,0x83,0xe4,0xf0,0xd9,0x45,0x08,0x83,0xec,0x14,0x53,0x8b,0x5d,0x0c};
    const uint8_t aeroBranch[]={0x80,0x7f,0x30,0,0x0f,0x84,0xf4,0,0,0};
    const uint8_t mass[]={0x51,0xd9,0x81,0xcc,0,0,0,0xd9,0x1c,0x24};
    const uint8_t aeroCtor[]={0x56,0x8b,0xf1};
    const uint8_t aeroCtorTail[]={0xc6,0x46,0x30,0x01,0x8b,0xc6,0x5e,0xc3};
    const uint8_t aeroAllocation[]={0x6a,0x0b,0x55,0x8b,0xc8};
    const uint8_t sizeStore[]={0x8b,0xc8,0x66,0x89,0x68,0x04};
    const uint8_t allocationSize[]={0xbd,0x40,0,0,0};
    float limit=0,squared=0,ten=0,negative=0,zero=1;
    const auto& p=*layout;
    const auto at=image.base;
    if (!Read(at+p.aeroVt+0x18,limit) || !Read(at+p.aeroVt+0x1c,squared) ||
        !Read(at+p.ten,ten) || !Read(at+p.negative,negative) || !Read(at+p.zero,zero) ||
        limit!=16.66666030883789f || std::fabs(squared-limit*limit)>=0.001f ||
        ten!=10.f || negative!=-1.f || zero!=0.f) return false;
    nativeLimit=limit;
    const uint8_t engineReturn[]={0xc2,0x14,0};
    const uint8_t vtableStore[]={0xc7,0x06};
    return image.Match(p.ratio,ratio) && image.Match(p.ratio+0x25,ratioForward) &&
        image.Match(p.engine,engine) && image.Match(p.engine+0x30,engineCall) &&
        image.Calls(p.engine+0x35,p.baseEngine) && image.Match(p.engine+0x3a,engineReturn) &&
        image.Match(p.aero,aero) && image.Calls(p.aero+0x1d,p.baseAero) && image.Match(p.aero+0x22,aeroBranch) &&
        image.Match(p.mass,mass) && image.Match(p.ctor,aeroCtor) && image.Calls(p.ctor+3,p.baseAeroCtor) &&
        image.Match(p.ctor+8,vtableStore) && image.PointsTo(p.ctor+10,p.aeroVt) && image.Match(p.ctor+14,aeroCtorTail) &&
        image.Match(p.allocation,aeroAllocation) && image.Calls(p.allocation+5,p.allocator) &&
        image.Match(p.allocation+10,sizeStore) && image.Calls(p.allocation+16,p.ctor) && image.Match(p.sizeLoad,allocationSize) &&
        image.PointsTo(p.aero+0x5c,p.aeroVt+0x1c) && image.PointsTo(p.aero+0x71,p.aeroVt+0x18) &&
        image.PointsTo(p.aero+0x7f,p.negative) && image.PointsTo(p.aero+0x98,p.zero) && image.PointsTo(p.aero+0xcb,p.ten) &&
        image.PointsTo(p.transmissionVt+0x20,p.ratio) && image.PointsTo(p.engineVt+0x0c,p.engine) &&
        image.PointsTo(p.aeroVt+0x0c,p.aero) && image.PointsTo(p.aeroVt+0x10,p.drag) && image.PointsTo(p.aeroVt+0x14,p.lift);
}
bool Eligible(void* component,void* vehicle,uintptr_t slot,uintptr_t expectedVt) {
    if(!ready.load(std::memory_order_acquire) || !enabled.load(std::memory_order_relaxed))return false;
    const auto h=reinterpret_cast<uintptr_t>(vehicle),c=reinterpret_cast<uintptr_t>(component);
    uintptr_t impl=0,actual=0,vt=0;
    return vehicle_player::IsPublishedHavok(h) && h && !(h&3) && h<=UINTPTR_MAX-0xd8 && c && !(c&3)
        && Read(h+slot,actual) && actual==c && Read(c,vt) && vt==image.base+expectedVt
        && Read(h+0xd4,impl) && vehicle_player::MatchesWheeledImpl(impl);
}
float __fastcall Ratio(void* transmission,void*,void* vehicle,const void* state) {
    const float value=reinterpret_cast<RatioFn>(originalRatio)(transmission,nullptr,vehicle,state);
    return Eligible(transmission,vehicle,0x2c,layout->transmissionVt) && std::isfinite(value) ? value/Factor : value;
}
void __fastcall Engine(void* engine,void*,float dt,void* vehicle,const void* input,const void* transmission,float* output) {
    reinterpret_cast<EngineFn>(originalEngine)(engine,nullptr,dt,vehicle,input,transmission,output);
    // The native calculation retains damage, incline, throttle, RPM, idle and
    // engine-braking behavior. Compensate only the taller final-drive ratio.
    if(output && Eligible(engine,vehicle,0x28,layout->engineVt) && std::isfinite(output[0])
        && std::isfinite(output[0]*Factor))output[0]*=Factor;
}
void __fastcall Aero(void* aero,void*,float dt,void* vehicle,float* output) {
    alignas(16) uint8_t local[0x40];
    uintptr_t body=0;float velocity[4]{},drag=0;
    const auto h=reinterpret_cast<uintptr_t>(vehicle);
    const bool valid=output && Eligible(aero,vehicle,0x38,layout->aeroVt)
        && Read(reinterpret_cast<uintptr_t>(aero),local,sizeof local)
        && Read(h+0x18,body) && body && !(body&3) && body<=UINTPTR_MAX-0x1b0
        && Read(body+0x1a0,velocity,sizeof velocity);
    if(!valid) {
        reinterpret_cast<AeroFn>(originalAero)(aero,nullptr,dt,vehicle,output);return;
    }
    std::memcpy(&drag,local+0x10,4);
    const float speed=std::hypot(velocity[0],velocity[1]);
    if(!std::isfinite(drag) || drag<0 || !std::isfinite(speed)
        || !std::isfinite(velocity[3]) || speed>1000.f) {
        reinterpret_cast<AeroFn>(originalAero)(aero,nullptr,dt,vehicle,output);return;
    }
    // Borrow a read-only component snapshot for this call. The original owns no
    // state in this type; virtual drag/lift helpers read only scalar fields.
    // Lift, extra gravity and all other parameters retain their native values.
    const bool limiter=local[0x30]!=0;
    local[0x30]=0;drag/=Factor*Factor;std::memcpy(local+0x10,&drag,4);
    reinterpret_cast<AeroFn>(originalAero)(local,nullptr,dt,vehicle,output);
    if(limiter && speed>nativeLimit*Factor) {
        const float mass=reinterpret_cast<MassFn>(image.base+layout->mass)(reinterpret_cast<void*>(body+0xd0),nullptr);
        const float over=speed/Factor-nativeLimit;
        const float force=10.f*mass*over*over;
        if(std::isfinite(force) && mass>=0) {
            const float scale=-force/speed;
            output[0]+=velocity[0]*scale;output[1]+=velocity[1]*scale;
            output[3]+=velocity[3]*scale;
        }
    }
}
}

bool Install(HMODULE module,PatchFn patch) {
    AcquireSRWLockExclusive(&installLock);
    if(attempted) {
        const bool result=image.base==reinterpret_cast<uintptr_t>(module) && Ready();
        ReleaseSRWLockExclusive(&installLock);return result;
    }
    const bool identified=image.Identify(module);
    layout=image.steam ? &Steam : &Gog;
    const auto base=image.base;
    const bool verified=patch && identified && Verify();
    bool ratio=false,engine=false,aero=false;
    if(verified) {
        // Pass the known whole instructions to the installer. Re-reading the
        // target here would accept a different patch racing the initial guard.
        constexpr uint8_t ratioPro[]{0x8b,0x44,0x24,0x08,0x80,0x78,0x0d,0};
        constexpr uint8_t enginePro[]{0x8b,0x44,0x24,0x10,0xf3,0x0f,0x10,0};
        constexpr uint8_t aeroPro[]{0x55,0x8b,0xec,0x83,0xe4,0xf0};
        attempted=true;
        ratio=patch(base+layout->ratio,ratioPro,sizeof ratioPro,reinterpret_cast<void*>(&Ratio),&originalRatio);
        if(ratio) engine=patch(base+layout->engine,enginePro,sizeof enginePro,reinterpret_cast<void*>(&Engine),&originalEngine);
        if(engine) aero=patch(base+layout->aero,aeroPro,sizeof aeroPro,reinterpret_cast<void*>(&Aero),&originalAero);
    }
    ready.store(ratio && engine && aero,std::memory_order_release);
    LOG("vehicle speed: guard=%d ratio=%d engine=%d aero=%d multiplier=1.30",int(verified),int(ratio),int(engine),int(aero));
    ReleaseSRWLockExclusive(&installLock);return Ready();
}
bool Ready(){return ready.load(std::memory_order_acquire);}
void SetEnabled(bool value){enabled.store(value,std::memory_order_release);}
}
