// Separate from the wheeled aero hook. Only the native game tick resolves
// the driver, rig and physics body. No body pointers survive a tick.
namespace fan_boost {
static fc2vr::fan::Burst state;
static SRWLOCK lock=SRWLOCK_INIT;
struct Guard {
    Guard(){AcquireSRWLockExclusive(&lock);}
    ~Guard(){ReleaseSRWLockExclusive(&lock);}
};
static std::atomic<bool> requested{false};
static void Publish(){requested.store(state.pending || state.end);}
static uint8_t* Body(uint8_t* vehicle,uint8_t* entity,unsigned& stage) {
    if(!gameaddr::Verified() || !entity || !vehicle
        || IsBadReadPtr(vehicle,0x1c) || IsBadReadPtr(entity,0xa0)
        || *reinterpret_cast<int*>(vehicle+0x14)!=1)return nullptr;
    auto* handle=*reinterpret_cast<Handle**>(vehicle+8);
    if(!handle || IsBadReadPtr(handle,sizeof(Handle)) || handle->ent!=entity)return nullptr;
    stage=1;
    if(ReadRepairModel(entity).profile!=&repair::FanBoat)return nullptr;
    stage=2;
    // GOG floating vehicle lookup from 0x101b0e70. The boat uses
    // the rigid-body base at +0x68, not the car's wheel simulation.
    if(!*reinterpret_cast<uintptr_t*>(g_base+gameaddr::LocalRva(0xf2d998)))return nullptr;
    auto* comp=static_cast<uint8_t*>(((GetComp_t)A(0x104E2CC0))(entity,nullptr,(void*)(g_base+gameaddr::LocalRva(0xf2d9b0))));
    if(!comp || IsBadReadPtr(comp,0x68))return nullptr;
    unsigned n=*reinterpret_cast<unsigned*>(comp+0x64);
    auto** list=*reinterpret_cast<uint8_t***>(comp+0x60);
    if(!n || n>64 || !list || IsBadReadPtr(list,n*sizeof(*list)))return nullptr;
    stage=3;
    auto* wrapper=list[0];
    if(!wrapper || IsBadReadPtr(wrapper,0x60) || *reinterpret_cast<Handle**>(wrapper+8)!=handle)return nullptr;
    auto* impl=*reinterpret_cast<uint8_t**>(wrapper+0x54);
    stage=4;
    if(*reinterpret_cast<uintptr_t*>(wrapper)!=g_base+gameaddr::LocalRva(0xddd540) || !impl
        || impl!=*reinterpret_cast<uint8_t**>(wrapper+0x5c) || IsBadReadPtr(impl,0x1a0)
        || *reinterpret_cast<uintptr_t*>(impl)!=g_base+gameaddr::LocalRva(0xddef00)
        || *reinterpret_cast<uint8_t**>(impl+0x19c)!=wrapper)return nullptr;
    stage=5;
    auto* rb=*reinterpret_cast<uint8_t**>(impl+0x68);
    if(!rb || IsBadReadPtr(rb,0x1c0) || !*reinterpret_cast<void**>(rb+8)
        || rb[0xd8]<1 || rb[0xd8]>5 || !(*reinterpret_cast<float*>(rb+0x19c)>0))return nullptr;
    auto* vt=*reinterpret_cast<uintptr_t**>(rb+0xd0);
    if(!vt || IsBadReadPtr(vt,0x48))return nullptr;
    for(int i:{16,17})if(vt[i]<g_base+0x1000 || vt[i]>=g_base+0xd7a000)return nullptr;
    return rb;
}
}
void ConfigureFanNitro(bool enabled,const notebook::Values& v) {
    using I=notebook::Id;
    fan_boost::Guard guard;
    auto& b=fan_boost::state;
    b.Stop(GetTickCount64());
    b.cfg={enabled && v[I::FanEnabled]!=0,std::clamp(v[I::FanPercent],10,100),
        std::clamp(v[I::FanBurst],5,30),std::clamp(v[I::NitroCooldown],0,300),
        fc2vr::nitro::Activation(v[I::NitroGesture])};
    if(!b.cfg.cooldown)b.ready=0;
    fan_boost::Publish();
    LOG("fan nitro: enabled=%d speed=+%d%% duration=%ds",b.cfg.enabled,b.cfg.percent,b.cfg.seconds);
}
bool FanNitroRequested(){return fan_boost::requested.load();}
bool FanNitroInput(uintptr_t vehicle,float stickY) {
    fan_boost::Guard guard;
    auto& b=fan_boost::state;
    const auto before=b.pending;
    bool cue=b.Input(GetTickCount64(),vehicle,stickY);
    if(b.pending && !before)LOG("fan nitro: requested");
    fan_boost::Publish();
    return cue;
}
void FanNitroTick(uintptr_t vehicle,uintptr_t entity) {
    auto& b=fan_boost::state;
    {
        fan_boost::Guard guard;
        auto time=GetTickCount64();
        if(!b.Current(time,vehicle)){
            if(b.end && time>=b.end+1000 && vehicle && vehicle==b.driver && entity
                && !IsBadReadPtr((void*)entity,0x70)){
                float f[3];memcpy(f,(void*)(entity+0x40),sizeof f);
                if(std::fabs(Dot3(f,f)-1)<.05f){
                    LOG("fan nitro: recovery ended +%u ms pitch=%.2f deg",unsigned(time-b.end),
                        std::atan2(f[2],std::hypot(f[0],f[1]))*57.29578f);
                }else LOG("fan nitro: invalid final orientation");
            }else if(b.end)LOG("fan nitro: driver or input changed");
            b.Stop(time);fan_boost::Publish();return;
        }
    }
    auto* ent=reinterpret_cast<uint8_t*>(entity);
    unsigned stage=0;
    auto* rb=fan_boost::Body(reinterpret_cast<uint8_t*>(vehicle),ent,stage);
    fan_boost::Guard guard;
    const auto now=GetTickCount64();
    if(!b.Current(now,vehicle))return;
    if(!rb){
        LOG("fan nitro: skipped, driver/rig/body check %u",stage);
        b.Stop(now);fan_boost::Publish();return;
    }
    float v[3],w[3],f[3];
    memcpy(v,rb+0x1a0,sizeof v);memcpy(w,rb+0x1b0,sizeof w);memcpy(f,ent+0x40,sizeof f);
    float h=std::hypot(f[0],f[1]);
    if(!(h>.65f && h<1.05f && std::fabs(Dot3(f,f)-1)<.05f && *reinterpret_cast<float*>(ent+0x58)>.65f
        && Dot3(v,v)<2500 && std::fabs(v[2])<6 && Dot3(w,w)<12)){
        b.Stop(now);fan_boost::Publish();LOG("fan nitro: interrupted by attitude or impact");return;
    }
    const float x=f[0]/h,y=f[1]/h;
    const float speed=v[0]*x+v[1]*y,pitch=std::atan2(f[2],h);
    float dv,dw;
    const bool begin=b.pending!=0;
    if(!b.Step(now,speed,pitch,w[0]*y-w[1]*x,dv,dw)){
        b.Stop(now);fan_boost::Publish();LOG("fan nitro: speed or pitch outside limits");return;
    }
    v[0]+=dv*x;v[1]+=dv*y;
    w[0]+=dw*y;w[1]-=dw*x;
    if(dv>0)RbSetVel(rb,v,false);
    if(dw!=0)RbSetVel(rb,w,true);
    static uint64_t report=0;
    if(begin || now>=report){
        report=now+500;
        LOG("fan nitro: %s speed=%.1f target=%.1f km/h pitch=%.1f deg",begin?"started":now<b.end?"active":"leveling",
            speed*3.6f,b.target*3.6f,pitch*57.29578f);
    }
}
