#include "vehicle_speed.h"
#include "arms.h"
#include "vehicle_player.h"
#include "vehicle_physics_image.h"
#include "log.h"
#include "common/vehicle_nitro.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>

namespace vehicle_speed {
namespace {
constexpr float Factor=1.3f;
constexpr uint64_t NitroRecoveryMs=5000;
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
std::atomic<bool> nitroEnabled{false};
NitroSettings nitroSettings;
std::atomic<uintptr_t> nitroHavok{0};
SRWLOCK nitroLock=SRWLOCK_INIT;
struct NitroState {
    fc2vr::nitro::Gesture gesture;
    vehicle_player::DrivingLease driver;
    uint64_t startedAt=0,pendingUntil=0,until=0,cooldownUntil=0,recoverUntil=0,inputAt=0,observeAt=0;
    const char* waiting=nullptr;
    bool notify=false;
} nitro;

struct BoostFrame {
    uintptr_t entity=0;
    bool boost=false,pending=false,observe=false;
    uint64_t request=0;
    float factor=1.f;
};
BoostFrame ReadBoost(uintptr_t havok) {
    if(!NitroEnabled() || nitroHavok.load(std::memory_order_acquire)!=havok || !havok) return {};
    const auto current=vehicle_player::CurrentDriver();
    if(current.havok!=havok) return {};
    const auto now=GetTickCount64();
    AcquireSRWLockShared(&nitroLock);
    BoostFrame frame{};
    if(current.serial==nitro.driver.serial && current.entity==nitro.driver.entity) {
        const bool fresh=now-nitro.inputAt<=250;
        frame.pending=fresh && now<nitro.pendingUntil;
        frame.boost=frame.pending || (fresh && now<nitro.until);
        frame.request=nitro.pendingUntil;
        frame.factor=1.f+float(nitroSettings.percent)/100.f;
        frame.observe=frame.boost && !frame.pending && nitro.observeAt && now>=nitro.observeAt;
        if(frame.boost || now<nitro.cooldownUntil || now<nitro.recoverUntil) frame.entity=current.entity;
    }
    ReleaseSRWLockShared(&nitroLock);
    return frame;
}

// The chase task sets both factors every update. Let the engine restore them
// itself on its next update after braking, leaving the vehicle or timing out.
using SetFactor=void(__fastcall*)(void*,void*,float);
void *originalPower=nullptr,*originalGearing=nullptr;
std::atomic<bool> chaseReady{false};
bool NeutralizeChase(void* impl) {
    if(!chaseReady.load() || !NitroEnabled())return false;
    const auto driver=nitroHavok.load();
    if(!driver || vehicle_player::MatchesWheeledImpl(reinterpret_cast<uintptr_t>(impl)))return false;
    const auto burst=ReadBoost(driver);
    return burst.boost && !burst.pending;
}
void __fastcall ChasePower(void* impl,void* edx,float value) {
    if(value>1.f && NeutralizeChase(impl)) {
        static std::atomic<unsigned> reports{};
        if(reports++<8) LOG("vehicle nitro: chase power %.3f -> stock",double(value));
        value=1.f;
    }
    reinterpret_cast<SetFactor>(originalPower)(impl,edx,value);
}
void __fastcall ChaseGearing(void* impl,void* edx,float value) {
    if(value>0.f && value<1.f && NeutralizeChase(impl)) {
        static std::atomic<unsigned> reports{};
        if(reports++<8) LOG("vehicle nitro: chase ratio %.3f -> stock",double(value));
        value=1.f;
    }
    reinterpret_cast<SetFactor>(originalGearing)(impl,edx,value);
}

void NotePending(const BoostFrame& frame,const char* reason) {
    if(!frame.pending) return;
    AcquireSRWLockExclusive(&nitroLock);
    if(nitro.pendingUntil==frame.request) nitro.waiting=reason;
    ReleaseSRWLockExclusive(&nitroLock);
}

bool BeginBoost(const BoostFrame& frame,uintptr_t havok,float speed,float limit,bool finiteW) {
    if(!frame.pending) return true;
    const auto now=GetTickCount64();
    AcquireSRWLockExclusive(&nitroLock);
    const bool current=nitro.driver.havok==havok && frame.request==nitro.pendingUntil
        && now<nitro.pendingUntil && now-nitro.inputAt<=250;
    if(current) {
        nitro.pendingUntil=0;
        nitro.startedAt=now;
        nitro.until=now+1000u*nitroSettings.burstSeconds;
        nitro.cooldownUntil=nitro.until+1000u*nitroSettings.cooldownSeconds;
        nitro.recoverUntil=nitro.until+NitroRecoveryMs;
        nitro.notify=true;
        nitro.observeAt=now+500;
        LOG("vehicle nitro: applied speed=%.1f target=%.1f km/h duration=%u s cooldown=%u s velocityWFinite=%d",
            double(speed*3.6f),double(limit*3.6f),unsigned(nitroSettings.burstSeconds),
            unsigned(nitroSettings.cooldownSeconds),int(finiteW));
    }
    ReleaseSRWLockExclusive(&nitroLock);
    return current;
}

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
    if(!ready.load(std::memory_order_acquire))return false;
    const auto h=reinterpret_cast<uintptr_t>(vehicle),c=reinterpret_cast<uintptr_t>(component);
    uintptr_t impl=0,actual=0,vt=0;
    return vehicle_player::IsPublishedHavok(h) && h && !(h&3) && h<=UINTPTR_MAX-0xd8 && c && !(c&3)
        && Read(h+slot,actual) && actual==c && Read(c,vt) && vt==image.base+expectedVt
        && Read(h+0xd4,impl) && vehicle_player::MatchesWheeledImpl(impl);
}
float __fastcall Ratio(void* transmission,void*,void* vehicle,const void* state) {
    const float value=reinterpret_cast<RatioFn>(originalRatio)(transmission,nullptr,vehicle,state);
    return enabled.load(std::memory_order_relaxed) && Eligible(transmission,vehicle,0x2c,layout->transmissionVt)
        && std::isfinite(value) ? value/Factor : value;
}
void __fastcall Engine(void* engine,void*,float dt,void* vehicle,const void* input,const void* transmission,float* output) {
    reinterpret_cast<EngineFn>(originalEngine)(engine,nullptr,dt,vehicle,input,transmission,output);
    // The native calculation retains damage, incline, throttle, RPM, idle and
    // engine-braking behavior. Compensate only the taller final-drive ratio.
    if(output && enabled.load(std::memory_order_relaxed) && Eligible(engine,vehicle,0x28,layout->engineVt) && std::isfinite(output[0])
        && std::isfinite(output[0]*Factor))output[0]*=Factor;
}
void __fastcall Aero(void* aero,void*,float dt,void* vehicle,float* output) {
    alignas(16) uint8_t local[0x40];
    uintptr_t body=0;float velocity[4]{},drag=0;
    const auto h=reinterpret_cast<uintptr_t>(vehicle);
    const auto boost=ReadBoost(h);
    const bool speedEnabled=enabled.load(std::memory_order_relaxed);
    const float speedFactor=speedEnabled ? Factor : 1.f;
    const bool valid=output && (boost.entity || speedEnabled) && Eligible(aero,vehicle,0x38,layout->aeroVt)
        && Read(reinterpret_cast<uintptr_t>(aero),local,sizeof local)
        && Read(h+0x18,body) && body && !(body&3) && body<=UINTPTR_MAX-0x1b0
        && Read(body+0x1a0,velocity,sizeof velocity);
    if(!valid) {
        NotePending(boost,"vehicle physics unavailable");
        reinterpret_cast<AeroFn>(originalAero)(aero,nullptr,dt,vehicle,output);return;
    }
    std::memcpy(&drag,local+0x10,4);
    const float speed=std::hypot(velocity[0],velocity[1]);
    const bool badDrag=!std::isfinite(drag) || drag<0;
    const bool finiteW=std::isfinite(velocity[3]);
    // Nitro's longitudinal impulse only consumes physical XYZ data. The
    // fourth lane is optional here, and is used only by legacy aero damping.
    if(badDrag || !std::isfinite(speed) || speed>1000.f
        || (boost.entity ? !std::isfinite(velocity[2]) : !finiteW)) {
        NotePending(boost,badDrag ? "invalid aerodynamic drag" : "invalid physical velocity");
        reinterpret_cast<AeroFn>(originalAero)(aero,nullptr,dt,vehicle,output);return;
    }
    // Borrow a read-only component snapshot for this call. The original owns no
    // state in this type; virtual drag/lift helpers read only scalar fields.
    // Lift, extra gravity and all other parameters retain their native values.
    const bool limiter=local[0x30]!=0;
    const float baseLimit=nativeLimit*speedFactor;
    if(!speedEnabled && !boost.boost && (!limiter || speed<=baseLimit)) {
        reinterpret_cast<AeroFn>(originalAero)(aero,nullptr,dt,vehicle,output);
        return;
    }
    local[0x30]=0;
    drag/=speedFactor*speedFactor;
    std::memcpy(local+0x10,&drag,4);
    reinterpret_cast<AeroFn>(originalAero)(local,nullptr,dt,vehicle,output);
    const float speedLimit=baseLimit*(boost.boost ? boost.factor : 1.f);
    if(boost.observe) {
        AcquireSRWLockExclusive(&nitroLock);
        const auto now=GetTickCount64();
        if(nitro.driver.havok==h && nitro.observeAt && now>=nitro.observeAt && now<nitro.until) {
            LOG("vehicle nitro: observed speed=%.1f target=%.1f km/h velocityWFinite=%d",
                double(speed*3.6f),double(speedLimit*3.6f),int(finiteW));
            nitro.observeAt=0;
        }
        ReleaseSRWLockExclusive(&nitroLock);
    }
    const bool overspeed=limiter && speed>speedLimit;
    if(!boost.boost && !overspeed) return;
    const float mass=reinterpret_cast<MassFn>(image.base+layout->mass)(reinterpret_cast<void*>(body+0xd0),nullptr);
    const char* waiting="physics step or mass unavailable";
    bool applied=false;
    if(boost.boost && std::isfinite(mass) && mass>0.f && dt>=.001f && dt<=.1f) {
        waiting="vehicle orientation unavailable";
        float axes[8]{};
        // Entity rows 1 and 2 are forward and up, as used by the speed hold.
        if(Read(boost.entity+0x40,axes,sizeof axes) && std::isfinite(axes[6]) && axes[6]>.5f) {
            const float horizontal=std::hypot(axes[0],axes[1]);
            if(horizontal>.5f && horizontal<1.1f) {
                const float x=axes[0]/horizontal, y=axes[1]/horizontal;
                const float forward=velocity[0]*x+velocity[1]*y;
                const float sideways=velocity[0]*y-velocity[1]*x;
                const float target=std::sqrt(std::max(0.f,speedLimit*speedLimit-sideways*sideways));
                const float longitudinal=output[0]*x+output[1]*y;
                const float force=mass*(target-forward)/dt-longitudinal;
                waiting=forward<-1.f ? "vehicle moving in reverse" : "no forward impulse needed";
                if(forward>=-1.f && forward<=target && force>0.f && std::isfinite(force)
                    && BeginBoost(boost,h,speed,speedLimit,finiteW)) {
                    output[0]+=force*x;
                    output[1]+=force*y;
                    applied=true;
                }
            }
        }
    }
    if(boost.pending && !applied) {
        // An unspent request preserves the normal limiter until force is added.
        NotePending(boost,waiting);
        if(!speedEnabled) {
            reinterpret_cast<AeroFn>(originalAero)(aero,nullptr,dt,vehicle,output);
            return;
        }
    }
    const float effectiveLimit=boost.pending && !applied ? baseLimit : speedLimit;
    if(limiter && speed>effectiveLimit) {
        const float over=(speed-effectiveLimit)/speedFactor;
        // The stock quadratic limiter would brake extremely hard at twice
        // its normal threshold. Limit only the post-nitro recovery force.
        const float deceleration=10.f*over*over;
        const float force=mass*(boost.entity && (!boost.pending || applied) ? std::min(deceleration,8.f) : deceleration);
        if(std::isfinite(force) && mass>=0) {
            const float scale=-force/speed;
            output[0]+=velocity[0]*scale;output[1]+=velocity[1]*scale;
            if(finiteW) output[3]+=velocity[3]*scale;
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
    if(aero) {
        const uintptr_t power=image.steam?0x4aacf0:0x49d0c0, gearing=power+0x20;
        constexpr uint8_t p[]={0xf3,0x0f,0x10,0x81,0xe0,1,0,0};
        constexpr uint8_t g[]={0xf3,0x0f,0x10,0x81,0xdc,1,0,0};
        constexpr uint8_t pTail[]={0xf3,0x0f,0x59,0x44,0x24,4,0xf3,0x0f,0x11,0x81,0xc4,1,0,0,0xc2,4,0};
        constexpr uint8_t gTail[]={0x8b,0x81,0x84,1,0,0,0x8b,0x48,0x2c,0xf3,0x0f,0x59,0x44,0x24,4,0xf3,0x0f,0x11,0x41,0x10,0xc2,4,0};
        chaseReady=image.Match(power,p) && image.Match(gearing,g)
            && image.Match(power+8,pTail) && image.Match(gearing+8,gTail)
            && patch(base+power,p,sizeof p,reinterpret_cast<void*>(&ChasePower),&originalPower)
            && patch(base+gearing,g,sizeof g,reinterpret_cast<void*>(&ChaseGearing),&originalGearing);
        LOG("vehicle nitro: chase factor guards=%d",int(chaseReady.load()));
    }
    LOG("vehicle speed: guard=%d ratio=%d engine=%d aero=%d multiplier=1.30",int(verified),int(ratio),int(engine),int(aero));
    ReleaseSRWLockExclusive(&installLock);return Ready();
}
bool Ready(){return ready.load(std::memory_order_acquire);}
void SetEnabled(bool value){enabled.store(value,std::memory_order_release);}
bool NitroEnabled(){return Ready() && nitroEnabled.load(std::memory_order_relaxed);}
// Begin the lift only once the aero callback has accepted the impulse.
uint64_t LiftStart(uintptr_t havok,uintptr_t entity) {
    if(!havok || !entity || nitroHavok.load()!=havok || !NitroEnabled())return 0;
    const auto driver=vehicle_player::CurrentDriver();
    AcquireSRWLockShared(&nitroLock);
    const auto now=GetTickCount64();
    const bool active=driver.havok==havok && driver.entity==entity &&
        driver.serial==nitro.driver.serial && nitro.driver.havok==havok &&
        !nitro.pendingUntil && now<nitro.until && now-nitro.inputAt<=250 && now-nitro.startedAt<1800;
    const auto started=active?nitro.startedAt:0;
    ReleaseSRWLockShared(&nitroLock);
    return started;
}
void SetNitroSettings(NitroSettings settings) {
    settings.percent=std::clamp(settings.percent,10,100);
    settings.burstSeconds=std::clamp(settings.burstSeconds,5,30);
    settings.cooldownSeconds=std::clamp(settings.cooldownSeconds,0,300);
    AcquireSRWLockExclusive(&nitroLock);
    const auto now=GetTickCount64();
    if(now<nitro.until) nitro.recoverUntil=now+NitroRecoveryMs;
    nitroSettings=settings;
    nitro.pendingUntil=nitro.until=nitro.observeAt=0;
    nitro.notify=false;
    nitro.gesture={};
    if(!settings.cooldownSeconds) nitro.cooldownUntil=0;
    if(!settings.enabled) nitroHavok.store(0,std::memory_order_release);
    nitroEnabled.store(settings.enabled,std::memory_order_release);
    ReleaseSRWLockExclusive(&nitroLock);
}

NitroInputResult NitroInput(bool drivable,bool brake,float stickY) {
    if(!NitroEnabled()) return {};
    const auto now=GetTickCount64();
    const auto driver=vehicle_player::CurrentDriver();
    bool requested=false;
    AcquireSRWLockExclusive(&nitroLock);
    if(!nitroSettings.enabled) {
        ReleaseSRWLockExclusive(&nitroLock);
        return {};
    }
    const bool same=driver.havok && driver.serial==nitro.driver.serial && driver.havok==nitro.driver.havok;
    if(nitro.pendingUntil && (now>=nitro.pendingUntil || !drivable || brake || !same)) {
        const char* reason=brake ? "brake pressed" : (!drivable || !same) ? "driver context changed"
            : (nitro.waiting ? nitro.waiting : "no eligible physics step");
        LOG("vehicle nitro: request ended without boost (%s), no cooldown",reason);
        nitro.pendingUntil=0;
    }
    if(!drivable || brake || !same) {
        if(now<nitro.until) {
            nitro.cooldownUntil=now+1000u*nitroSettings.cooldownSeconds;
            nitro.recoverUntil=now+NitroRecoveryMs;
        }
        nitro.until=0;
    }
    if(!same) nitroHavok.store(0,std::memory_order_release);
    if(drivable && driver.havok) nitro.inputAt=now;
    const bool trigger=nitro.gesture.Update(now,drivable && !brake && driver.havok,stickY,nitroSettings.mode);
    if(trigger && !nitro.pendingUntil) {
        if(now>=nitro.cooldownUntil) {
            nitro.driver=driver;
            nitro.pendingUntil=now+fc2vr::nitro::RequestMs;
            nitro.waiting=nullptr;
            nitroHavok.store(driver.havok,std::memory_order_release);
            requested=true;
            LOG("vehicle nitro: request gesture=%u entity=%p",unsigned(nitroSettings.mode),reinterpret_cast<void*>(driver.entity));
        } else {
            LOG("vehicle nitro: gesture during cooldown, %u s left",
                unsigned((nitro.cooldownUntil-now+999)/1000));
        }
    }
    const NitroInputResult result{nitro.notify && same && drivable && !brake,
        nitro.pendingUntil!=0 && nitro.waiting==nullptr};
    nitro.notify=false;
    ReleaseSRWLockExclusive(&nitroLock);
    if(requested) {
        arms::VehicleHealthSample health;
        if(arms::ReadVehicleHealth(driver.entity,health)) {
            LOG("vehicle nitro: request health entity=%p hp=%.1f/%.1f status=%d",
                reinterpret_cast<void*>(driver.entity),double(health.current),double(health.maximum),health.status);
        } else {
            LOG("vehicle nitro: request health unavailable entity=%p",reinterpret_cast<void*>(driver.entity));
        }
    }
    return result;
}
}
