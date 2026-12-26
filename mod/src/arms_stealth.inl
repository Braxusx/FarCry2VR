// Native sight and hearing remain independent. Only filter the listener's
// notification, never the damage event or the original visibility record.
namespace stealth {
using SightFn=float(__fastcall*)(void*,void*,uint8_t*,bool*);
using EventFn=void(__fastcall*)(uint8_t*,void*,const uint8_t*);
using LookupFn=bool(__fastcall*)(void*,void*,const uint32_t*,uint8_t**);
static SightFn sight;
static EventFn damage,hear;
static LookupFn lookup;
static uintptr_t pawnTable;
static std::atomic<bool> active{false};

template<class T> static T Field(const uint8_t* p,unsigned offset) {
    T v{}; memcpy(&v,p+offset,sizeof v);return v;
}
static float __fastcall Sight(void* evaluator,void* edx,uint8_t* context,bool* applies) {
    const float native=sight(evaluator,edx,context,applies);
    if(!fc2vr::prone::Active() || !context || !applies || !*applies || !(native>0.f))return native;
    const auto target=Field<uint8_t*>(context,0xc);
    if(!target || Field<uintptr_t>(target,0)!=pawnTable)return native;
    const auto pawn=Field<uint8_t*>(target,0x268);
    if(!pawn || Field<uintptr_t>(pawn,0x10)!=fc2vr::prone::crouched.load())return native;
    static std::atomic<unsigned> samples{};
    if(samples++<8)LOG("stealth: prone visibility %.4f -> %.4f",double(native),double(native*.8f));
    return native*.8f;
}

// Track IDs only. Never keep pointers to agents or knowledge records between ticks.
struct PawnId { uint64_t entity; uint32_t agent; DWORD tick; };
static SRWLOCK lock=SRWLOCK_INIT;
static PawnId ids[128][4]{},fallen[8]{};
static unsigned next=0;
static void Observe(const uint8_t* actor) {
    if(!active || !actor || Field<uintptr_t>(actor,0)!=pawnTable)return;
    const auto proxy=Field<const uint8_t*>(actor,4);
    if(!proxy)return;
    const auto id=Field<uint64_t>(proxy,0);
    const auto agent=Field<uint32_t>(actor,0xc);
    const DWORD now=GetTickCount();
    AcquireSRWLockExclusive(&lock);
    auto& bucket=ids[(id^(id>>32))%128];
    auto* slot=&bucket[0];
    for(auto& v:bucket) {
        if(v.entity==id || !v.entity) {slot=&v;break;}
        if(now-v.tick>now-slot->tick)slot=&v;
    }
    *slot={id,agent,now};
    ReleaseSRWLockExclusive(&lock);
}
static bool QuietWeapon() {
    const auto w=uintptr_t(g_curWeapon);
    if(!w)return false;
    const uint32_t key=g_typeKey;
    return meleeOwner.load()==w || key==0x08c66af9 || key==0x388ad603 || key==0x8aae16e2;
}
static bool FromPlayer(const uint8_t* stim) {
    auto player=g_playerEntR;
    return player && (EntOfHandle(Field<uint8_t*>(stim,0x40))==player ||
                      EntOfHandle(Field<uint8_t*>(stim,0x3c))==player);
}
static float Health(const uint8_t* component) {
    auto hp=Field<uint8_t*>(component,0x44);
    return hp ? Field<float>(hp,0x10) : NAN;
}
static void __fastcall Damage(uint8_t* component,void* edx,const uint8_t* stim) {
    const int type=stim?Field<int>(stim,0x48):0;
    if(!active || (type!=3 && type!=5) || !FromPlayer(stim) || !QuietWeapon() || !(Health(component)>0)) {
        damage(component,edx,stim);return;
    }
    const auto proxy=Field<const uint8_t*>(component,8);
    const auto id=proxy?Field<uint64_t>(proxy,0):0;
    damage(component,edx,stim);
    if(!id || !(Health(component)<=0))return;
    const DWORD now=GetTickCount();
    AcquireSRWLockExclusive(&lock);
    PawnId victim{};
    for(const auto& v:ids[(id^(id>>32))%128])if(v.entity==id)victim=v;
    const bool known=victim.entity==id && now-victim.tick<1000;
    if(known) {victim.tick=now;fallen[next++%8]=victim;}
    ReleaseSRWLockExclusive(&lock);
    static std::atomic<unsigned> samples{};
    if(samples++<24)LOG("stealth: quiet takedown type=%d victim=%016llx tracked=%d",type,(unsigned long long)id,int(known));
}
static bool Filter(uint8_t* processor,const uint8_t* stim) {
    if(!active || !stim || controls::LoadingControls())return false;
    const int type=Field<int>(stim,0x48);
    if(type!=1 && type!=2)return false;
    auto actor=Field<uint8_t*>(processor,4);
    if(!actor || Field<uintptr_t>(actor,0)!=pawnTable || Field<unsigned>(actor,0x26c)>1 ||
       Field<unsigned>(actor,0x274)>2)return false;
    // Only the low-level muzzle report. Footsteps, louder shots, explosions,
    // damage, visual sightings and discovery of a body still run normally.
    const int level=Field<int>(stim,0x58);
    if(type==1 && level>=1 && level<=3 && FromPlayer(stim) && QuietWeapon()) {
        static std::atomic<unsigned> samples{};
        if(samples++<12)LOG("stealth: quiet weapon report filtered level=%d key=%08x",level,unsigned(g_typeKey));
        return true;
    }
    const auto proxy=Field<const uint8_t*>(stim,0x3c);
    if(!proxy)return false;
    const auto id=Field<uint64_t>(proxy,0);
    const DWORD now=GetTickCount();
    PawnId victim{};
    AcquireSRWLockShared(&lock);
    for(const auto& v:fallen)if(v.entity==id && now-v.tick<800)victim=v;
    ReleaseSRWLockShared(&lock);
    if(!victim.entity || victim.agent==Field<uint32_t>(actor,0xc))return false;
    auto kb=Field<void*>(actor,0x28c+0x24);
    if(!kb)return false;
    uint8_t* entry=nullptr;
    const bool seen=lookup(kb,nullptr,&victim.agent,&entry) && entry &&
        (Field<unsigned>(entry,0)&7) && Field<float>(entry,0x44)>0.f;
    static std::atomic<unsigned> samples{};
    if(samples++<24)LOG("stealth: victim sound type=%d witness=%d filtered=%d",type,int(seen),int(!seen));
    return !seen;
}
static void __fastcall Hear(uint8_t* processor,void* edx,const uint8_t* stim) {
    if(!Filter(processor,stim))hear(processor,edx,stim);
}
static void Install(PatchFn patch,bool pawnTicks) {
    if(!gameaddr::Verified() || !patch)return;
    const bool steam=gameaddr::Detect()==gameaddr::Steam;
    pawnTable=A(0x10ec5078);
    if(!pawnTable)return;
    constexpr uint8_t eval[]={0x83,0xec,0xc,0x8b,0x44,0x24,0x14};
    constexpr uint8_t hurt[]={0x55,0x8b,0xec,0x83,0xe4,0xf0};
    constexpr uint8_t kb[]={0x8b,0x44,0x24,4,0x56,0x8b,0xf1,0x50,0x8d,0x4c,0x24,0xc};
    uint8_t sound[]={0xa1,0,0,0,0,0x83,0xec,0x10};
    const uintptr_t global=g_base+(steam?0x1607408:0x15567fc);
    memcpy(sound+1,&global,4);
    lookup=reinterpret_cast<LookupFn>(g_base+(steam?0xa235c0:0xa11d70));
    const bool sightOk=patch(g_base+(steam?0xa1d8a0:0xa0bfc0),eval,sizeof eval,
        reinterpret_cast<void*>(&Sight),reinterpret_cast<void**>(&sight));
    active=pawnTicks && !memcmp(reinterpret_cast<void*>(lookup),kb,sizeof kb)
        && patch(g_base+(steam?0x69c9c0:0x68f0d0),hurt,sizeof hurt,reinterpret_cast<void*>(&Damage),reinterpret_cast<void**>(&damage))
        && patch(g_base+(steam?0xa25ec0:0xa14680),sound,sizeof sound,reinterpret_cast<void*>(&Hear),reinterpret_cast<void**>(&hear));
    LOG("stealth: prone sight=%d quiet hearing=%d",int(sightOk),int(active.load()));
}
} // namespace stealth
