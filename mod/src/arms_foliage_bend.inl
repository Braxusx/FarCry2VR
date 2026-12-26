// Verified retail scene interaction path. Never change the actor, model, or global settings.
namespace foliage_bend {
using ::foliage_bend::snapshot;
using ::foliage_bend::mode;
using ::foliage_bend::radius;
static std::atomic<uint64_t> playerState{0};
static void publish(Handle* player){
    bool active=player && controls::MacheteEquipped() && controls::LocomotionControls()
        && !controls::VehicleMode() && !controls::MountedWeapon() && !controls::PassiveRide()
        && !freecam::BlocksGameplay() && xr::SessionRunning();
    auto state=snapshot(uintptr_t(player),GetTickCount(),active);
    auto old=playerState.exchange(state,std::memory_order_relaxed);
    if(uint32_t(old)!=uint32_t(state))DLOG("player=%p machete=%d",player,int(active));
}
struct Context { int mode; const float* position; };
static thread_local Context current{-1,nullptr};
using Query=void(__fastcall*)(void*,void*,const float*,const float*,float,const float*,const float*,void*,void*);
static void __fastcall query(void* self,void*,const float* pos,const float* delta,float broad,
                             const float* low,const float* high,void* transform,void* result){
    // 524B70 and 524E52: source record is {Handle*, xyz, ...}; compare identities only.
    uint32_t actor;
    memcpy(&actor,reinterpret_cast<const char*>(pos)-4,4);
    auto saved=current;
    auto state=playerState.load(std::memory_order_relaxed);
    current={mode(state,actor,GetTickCount()),pos};
    static thread_local unsigned count=0;
    if(current.mode>=0 && (++count==1 || count%300==0))
        DLOG("local query mode=%d broad=%.3f",current.mode,broad);
    reinterpret_cast<Query>(g_base+gameaddr::LocalRva(0x523d70))(self,nullptr,pos,delta,broad,low,high,transform,result);
    current=saved;
}
using Score=float(__cdecl*)(const float*,const float*,const float*,float,const float*,const float*,float);
static float __cdecl score(const float* a,const float* b,const float* root,float angle,
                           const float* start,const float* end,float r){
    auto native=reinterpret_cast<Score>(g_base+gameaddr::LocalRva(0x521d50));
    // At 523E20 half the actor AABB diagonal becomes arg 7. The first
    // score (+8) gates 524FF8. Leave the second score (+12) alone.
    float original=native(a,b,root,angle,start,end,r);
    if(current.mode<0)return original;
    float reduced=radius(current.mode,r);
    float effective=reduced==r?original:native(a,b,root,angle,start,end,reduced);
    if(!(effective>=0 && effective<=original))effective=original;
    float x=root[0]-current.position[0],y=root[1]-current.position[1];
    bool capped=effective>.1f && ::foliage_bend::outside(current.mode,r,x,y);
    if(capped)effective=0;
    static thread_local unsigned next[2][4]{};
    int category=capped?3:original>.1f?(effective>.1f?1:2):0;
    unsigned now=GetTickCount();
    unsigned& last=next[current.mode][category];
    if(!last || now-last>=250){
        last=now;

        DLOG("bend mode=%d root=(%.2f,%.2f) xy=%.3f radius=%.3f applied=%.3f score=%.4f adjusted=%.4f suppressed=%d root_cap=%d",
            current.mode,root[0],root[1],sqrtf(x*x+y*y),r,reduced,original,effective,int(category>=2),int(capped));
    }
    return effective;
}
}
