namespace special_reload {
using namespace fc2vr::special_reload;
using manual_pistol::Owner;
using fc2vr::presentation::Matrix;
using fc2vr::presentation::NativePistolPose;
static fc2vr::presentation::NativePistolPoses poses;
static NativePistolPose crossbowGrip;
static fc2vr::mortar::AuthoredPose mortarPose;
static std::atomic<bool> manualSpasPump{true};
static SRWLOCK lock=SRWLOCK_INIT;
// Thiscall, no stack arguments. Native resolves the casing resource and
// current bone transform from the strategy on every invocation.
using SpawnBulletCase=void (__fastcall*)(void*,void*);
static SpawnBulletCase originalBulletCase=nullptr;
struct MortarModel { M4 world, mouth, plate; };
static constexpr int MortarBones=fc2vr::mortar::AuthoredPose::BoneCount;
static constexpr std::uint64_t MortarSeatMs=150;
static fc2vr::special_reload::MortarDrop mortarDrop; // protected by lock
struct Entry {
    Owner owner;
    Cycle cycle;
    fc2vr::launchers::M79Flick flick;
    fc2vr::mortar::Placement mortar;
    MortarModel mortarModel{};
    fc2vr::mortar::Look mortarNeutral,mortarLook;
    Vec3 mortarContact{};
    M4 carriedMortar{},carriedMortarBones[MortarBones]{};
    fc2vr::mortar::AimPreview mortarAim;
    Vec3 previousRoundCenter{},previousRoundAxis{};
    std::uint64_t previousRoundAt=0,mortarCycleAt=0;
    fc2vr::authority::Stamp mortarGripSample{};
    std::uint64_t mortarRoom=0;
    M4 mortarSeatFrom{};
    int mortarSeatType=-1;
    const uint8_t* mortarSeatAttachment=nullptr;
    std::uint64_t mortarSettleAt=0,mortarSeatAt=0;
    std::uint64_t lastInput=0,mortarTraceAt=0;
    bool spentCase=false;
    fc2vr::crossbow_loading::Seating bolt;
    fc2vr::authority::Stamp boltSample{};
    std::uint64_t boltRoom=0;
    uint64_t boltGrabAt=0;
    bool manuallySeatedBolt=false;
};
static Entry entries[9];
static Entry* current=nullptr;
static struct Visual {
    Owner owner;
    const Rig* rig=nullptr;
    fc2vr::authority::Stamp stamp;
    std::uint64_t supportGripSeenMs=0;
    M4 target{},wristRelative{};
    ReloadRoundVisual props[5]{};
    unsigned count=0,staged=0;
    Grip grip=Grip::Free;
    int mortarType=0;
    float fraction=0;
    Vec3 actionContact{},actionPivot{},boxContact{},beltContact{},beltOffset{};
    fc2vr::body_gear::Pouch pouchPose{};
    bool showNative=false,hideAmmo=false,blocked=false,actionAvailable=false;
    bool pouch=false,rack=false,wristLocked=false,boxAvailable=false,beltAvailable=false;
    fc2vr::mortar::Placement mortar;
    MortarModel mortarModel{};
    M4 mortarBones[MortarBones]{};
    fc2vr::mortar::ShotPlan mortarShot;
    Vec3 mortarAimPoint{};
    bool mortarAimHit=false;
    uint8_t* mortarAttachment=nullptr;
    uint8_t* roundAttachment=nullptr;
    bool roundSeating=false;
    M4 roundWorld{};
    uint64_t boltGrabAt=0;
    float boltDraw=0;
} visual;
static struct Lease {
    Owner owner;
    manual_pistol::Lease::Part parts[18];
} lease;
static std::atomic<Bone*> presentedBones{},writtenBones{};
static Owner nativeButtonOwner;
static std::uint64_t nativeButtonUntil=0;
static uintptr_t mortarType=0;
static bool mortarManualLoad=false;
static bool mortarLookSupported=false;
static bool mortarRangeSupported=false;
static bool mortarShotSupported=false;
static constexpr uint8_t mortarRangeSelector[]={0x80,0x7e,0x79,0x00,0x8b,0x46,0x50};
static constexpr uint8_t mortarRangePitch[]={0x8b,0x46,0x50,0xf3,0x0f,0x10,0x40,0x3c,0xf3,0x0f,0x10,0x09,0xf3,0x0f,0x10,0x50,0x38};
using MortarPawn=void* (__fastcall*)(void*,void*);
using MortarLookup=Handle** (__fastcall*)(void*,void*,Handle**,uint32_t,uint32_t);
using MortarLaunch=void (__fastcall*)(void*,void*);
static MortarPawn mortarPawn=nullptr;
static MortarLookup mortarLookup=nullptr;
static MortarLaunch mortarLaunch=nullptr;
static MortarLaunch mortarAttachRound=nullptr;
static uintptr_t mortarManager=0;
static std::atomic<std::uint64_t> mortarAmmoCycle{};
static std::atomic<uint8_t*> mortarAttachment{},mortarRoundAttachment{};
static std::atomic<uint8_t*> heldMortarRoundAttachment{},heldMortarRoundGraphics{};
static std::atomic<bool> mortarPinReported{};
static std::atomic<bool> mortarRoundPinReported{};
static struct MortarRound {
    Handle* handle=nullptr;
    uint8_t* strategy=nullptr;
    uint8_t* attachment=nullptr;
    uint8_t* graphics=nullptr;
} mortarRound;
static constexpr float BoxGrabReach=.14f,BoxPullClear=.16f,BeltGrabReach=.115f,BeltTrayReach=.085f;

static M4 AsM4(const Matrix& m) {M4 out;memcpy(out.m,m.data(),64);return out;}
static Matrix AsMatrix(const M4& m) {Matrix out;memcpy(out.data(),m.m,64);return out;}
static uint8_t* MortarStrategy(const Owner& o) {
    if(!mortarType || !manual_pistol::Readable(o.controller,0x58))return nullptr;
    auto* strategy=*(uint8_t**)(o.controller+0x54);
    return manual_pistol::Readable(strategy,0x9c) && *(const uintptr_t*)strategy==mortarType
        && *(uint8_t* const*)(strategy+0x40)==o.weapon?strategy:nullptr;
}
static bool Inspect(Owner& o,const Rig*& rig) {
    if(!manual_pistol::supported || !manual_pistol::Mode() || !WeaponPresentationAllowed()
        || !g_curWeapon || !g_wGfx || !g_wSkel || !g_pawn)return false;
    o={};o.weapon=(uint8_t*)g_curWeapon;o.gfx=g_wGfx;o.sk=g_wSkel;o.pawn=g_pawn;
    if(!manual_pistol::Readable(o.weapon,0x28)||!manual_pistol::Readable(o.sk+0x20,16))return false;
    o.controller=*(uint8_t**)(o.weapon+0x24);
    o.bones=*(Bone**)(o.sk+0x20);o.count=*(int*)(o.sk+0x2C);
    if(o.count<7||o.count>18||!manual_pistol::Readable(o.bones,o.count*sizeof(Bone)))return false;
    rig=Match(o.bones,o.count);
    if(rig && rig->kind==Kind::Crossbow && !crossbow_reload::Active())return false;
    if(!rig || (rig->kind!=Kind::Mortar && !poses.Find(rig->ammoPose)) || (rig->actionPose&&!poses.Find(rig->actionPose)))return false;
    const bool enabled=rig->kind==Kind::Crossbow || (rig->kind==Kind::Flare?g_c.manualPistolReload:rig->kind==Kind::Spas?g_c.manualShotgunReload:g_c.manualRifleReload);
    auto wh=*(uint8_t**)(o.weapon+8);
    if(!enabled||!manual_pistol::Readable(wh,16))return false;
    o.entity=*(uint8_t**)(wh+12);
    return o.entity && manual_pistol::Graph(o)
        && (rig->kind!=Kind::Mortar || (mortarManualLoad && MortarStrategy(o)));
}
static int __fastcall MortarNativeDebit(void* inventory,void* edx,const void* ammo,int count) {
    // Equip can run before g_curWeapon sees the new held weapon.
    const auto controllerAddress=reinterpret_cast<uintptr_t>(inventory)-8;
    auto* controller=reinterpret_cast<uint8_t*>(controllerAddress);
    if(!UnlimitedLoadedAmmo() && mortarManualLoad && mortarPawn && g_c.manualRifleReload && mortarPose.shell.weaponKey && controls::Active()
        && manual_pistol::supported && g_pawn && inventory
        && manual_pistol::Readable(controller,0x58)) {
        Owner owner;
        owner.weapon=*(uint8_t**)controller;
        owner.controller=controller;
        if(manual_pistol::Readable(owner.weapon,0x28) && *(uint8_t**)(owner.weapon+0x24)==controller
            && MortarStrategy(owner) && mortarPawn(owner.weapon,nullptr)==g_pawn) {
            LOG("mortar: suppressed stock round transfer");
            return 0;
        }
    }
    return manual_pistol::debit(inventory,edx,ammo,count);
}
static uint8_t* LeftRoundAttachment(Handle* object) {
    if(!native_throw::Entity(object) || g_slot[20]<0)return nullptr;
    auto* node=*(uint8_t**)(object->ent+0x78);
    if(!manual_pistol::Readable(node,0x20) || *(int*)(node+0x1c)!=g_slot[20])return nullptr;
    auto* parent=*(Handle**)(node+0x18);
    return native_throw::Entity(parent) && parent->ent==g_playerEntR?node:nullptr;
}
static const uint32_t* MortarRoundIds(const uint8_t* strategy,int type) {
    return reinterpret_cast<const uint32_t*>(strategy+(type==1?0x88:0x90));
}
static Handle* LookupMortarRound(const uint8_t* strategy,int type) {
    if(!strategy || (type!=0 && type!=1) || !mortarLookup || !mortarManager || !*(void**)mortarManager)return nullptr;
    const auto* ids=MortarRoundIds(strategy,type);
    Handle* object=nullptr;
    if((ids[0]&ids[1])!=UINT32_MAX)mortarLookup(*(void**)mortarManager,nullptr,&object,ids[0],ids[1]);
    return object;
}
static void SetMortarRoundVisible(Handle* object,bool visible) {
    if(!stowed::setVisible || !LeftRoundAttachment(object))return;
    auto* entity=object->ent;
    if(((*(uint32_t*)(entity+0x70)&0x100)!=0)!=visible)stowed::setVisible(entity,nullptr,visible);
}
static void SetMortarRoundVisible(bool visible) {SetMortarRoundVisible(mortarRound.handle,visible);}
static void ClearMortarRound(bool hide) {
    heldMortarRoundGraphics=nullptr;
    heldMortarRoundAttachment=nullptr;
    mortarRoundAttachment=nullptr;
    // A reserved round can stay on the left-hand bone after holstering.
    // A round the game has detached for flight is outside this lease.
    if(hide)SetMortarRoundVisible(false);
    HandleRelease(mortarRound.handle);
    mortarRound={};
}
static const uint8_t* HeldMortarRound(const uint8_t* graphics) {
    return graphics && graphics==heldMortarRoundGraphics.load()?heldMortarRoundAttachment.load():nullptr;
}
static const Matrix& MortarRoundGrip() {return mortarPose.shell.wrist;}
static MortarLaunch mortarReplaceRound=nullptr;
using RoundPosition=void (__fastcall*)(void*,void*,Vec3);
using RoundVelocity=void (__fastcall*)(void*,void*,const float*);
static RoundPosition nativeRoundPosition=nullptr;
struct MortarShot {
    void* strategy;
    void* projectile=nullptr;
    fc2vr::mortar::ShotPlan plan;
    bool accepted=false,originApplied=false,velocityApplied=false;
};
static thread_local MortarShot* activeMortarShot=nullptr;

static void __fastcall SetMortarRoundPosition(void* entity,void* edx,Vec3 position) {
    auto* shot=activeMortarShot;
    if(shot && shot->projectile==entity && shot->plan.valid) {
        position=shot->plan.origin;
        shot->originApplied=true;
    }
    nativeRoundPosition(entity,edx,position);
}

static void __fastcall SetMortarRoundVelocity(const float* velocity,void* physics,RoundVelocity set,void* strategy) {
    auto* shot=activeMortarShot;
    float replacement[3];
    if(shot && shot->strategy==strategy && shot->originApplied) {
        Put3(replacement,shot->plan.velocity);
        velocity=replacement;
        shot->velocityApplied=true;
    }
    set(physics,nullptr,velocity);
}

static void __fastcall CompleteMortarShot(void* strategy,void* edx) {
    mortarReplaceRound(strategy,edx);
    if(activeMortarShot && activeMortarShot->strategy==strategy)activeMortarShot->accepted=true;
}
static void __fastcall LaunchMortarRound(void* strategy,void* edx) {
    Owner owner;const Rig* rig=nullptr;
    auto* native=static_cast<const uint8_t*>(strategy);
    const bool local=Inspect(owner,rig) && rig->kind==Kind::Mortar && MortarStrategy(owner)==native;
    const int type=local?*(const int*)(native+0x80):-1;
    MortarShot shot{strategy};
    AcquireSRWLockShared(&lock);
    const bool planted=local && manual_pistol::Same(owner,visual.owner) && visual.mortar.planted;
    if(planted && mortarShotSupported && xr::InputCurrent(visual.stamp,1))shot.plan=visual.mortarShot;
    ReleaseSRWLockShared(&lock);
    const int clip=planted?*(const int*)(owner.controller+0x20):-1;
    // The explosive branch consumes the clip in the signal handler before calling this function.
    const bool managed=(type==0 || type==1) && (clip==1 || (clip==0 && type==1));
    auto* firingRound=managed?LookupMortarRound(native,type):nullptr;
    if(native_throw::Entity(firingRound)) {
        shot.projectile=firingRound->ent;
        SetMortarRoundVisible(firingRound,true);
    }
    if(strategy==mortarRound.strategy && mortarRound.handle) {
        mortarRoundAttachment=nullptr;
        heldMortarRoundGraphics=nullptr;
        heldMortarRoundAttachment=nullptr;
    }
    auto* prior=activeMortarShot;
    activeMortarShot=managed?&shot:nullptr;
    mortarLaunch(strategy,edx);
    activeMortarShot=prior;
    if(shot.accepted && manual_pistol::Graph(owner)) {
        // Some native launch paths leave the manually loaded clip unchanged.
        const int remaining=*(const int*)(owner.controller+0x20);
        if(clip==1 && remaining==clip)manual_pistol::setClip(owner.weapon,nullptr,0);
        AcquireSRWLockExclusive(&lock);
        if(manual_pistol::Same(owner,visual.owner)){visual.blocked=true;mortarDrop={};}
        ReleaseSRWLockExclusive(&lock);
        if(mortarRound.strategy==strategy)ClearMortarRound(true);
        LOG("mortar: native shot accepted type %d clip %d -> %d entity=%p",type,clip,*(const int*)(owner.controller+0x20),shot.projectile);
        if(shot.velocityApplied)LOG("mortar: VR shot origin %.2f %.2f %.2f target %.2f %.2f %.2f",
            shot.plan.origin.x,shot.plan.origin.y,shot.plan.origin.z,shot.plan.target.x,shot.plan.target.y,shot.plan.target.z);
        else if(shot.plan.valid)LOG("mortar: native launch retained without a matching projectile origin");
    } else SetMortarRoundVisible(firingRound,false);
    HandleRelease(firingRound);
}

static bool InstallMortarShot(uintptr_t base) {
    constexpr uint32_t modelSpawn=0x0019cea7,fallbackSpawn=0x0019cf0e,velocity=0x0019d4a3;
    constexpr uint8_t spawnCode[]={0xe8,0x94,0x5b,0x33,0x00},fallbackCode[]={0xe8,0x2d,0x5b,0x33,0x00};
    constexpr uint8_t velocityCode[]={0x8d,0x4c,0x24,0x3c,0x51,0x8b,0xc8,0xff,0xd2};
    constexpr uint8_t gravity[]={0xcd,0xcc,0x1c,0x41};
    if(!gameaddr::LocalMatch(base,modelSpawn,spawnCode,sizeof spawnCode)
        || !gameaddr::LocalMatch(base,fallbackSpawn,fallbackCode,sizeof fallbackCode)
        || !gameaddr::LocalMatch(base,velocity,velocityCode,sizeof velocityCode)
        || !gameaddr::LocalMatch(base,0x00d9fc8c,gravity,sizeof gravity))return false;
    auto* first=reinterpret_cast<uint8_t*>(gameaddr::LocalAddress(base,0x10000000+modelSpawn));
    auto* last=reinterpret_cast<uint8_t*>(gameaddr::LocalAddress(base,0x10000000+fallbackSpawn));
    auto* setter=reinterpret_cast<uint8_t*>(gameaddr::LocalAddress(base,0x10000000+velocity));
    auto* stub=static_cast<uint8_t*>(VirtualAlloc(nullptr,10,MEM_COMMIT|MEM_RESERVE,PAGE_EXECUTE_READWRITE));
    if(!stub)return false;
    auto writeCall=[](uint8_t* site,uintptr_t target) {
        const uint32_t displacement=target-reinterpret_cast<uintptr_t>(site+5);
        site[0]=0xe8;memcpy(site+1,&displacement,4);
    };
    // ECX points to the native velocity, EAX is the physics object, EDX the
    // original setter and ESI the mortar strategy. The wrapper pops two args.
    const uint8_t adapter[]={0x56,0x52,0x89,0xc2,0xe8,0,0,0,0,0xc3};
    memcpy(stub,adapter,sizeof adapter);
    writeCall(stub+4,reinterpret_cast<uintptr_t>(&SetMortarRoundVelocity));
    FlushInstructionCache(GetCurrentProcess(),stub,sizeof adapter);
    const size_t span=last-first+sizeof fallbackCode;
    DWORD spawnProtection,velocityProtection;
    if(!VirtualProtect(first,span,PAGE_EXECUTE_READWRITE,&spawnProtection)) {
        VirtualFree(stub,0,MEM_RELEASE);return false;
    }
    if(!VirtualProtect(setter,sizeof velocityCode,PAGE_EXECUTE_READWRITE,&velocityProtection)) {
        VirtualProtect(first,span,spawnProtection,&spawnProtection);
        VirtualFree(stub,0,MEM_RELEASE);return false;
    }
    int32_t offset;
    memcpy(&offset,first+1,sizeof offset);
    nativeRoundPosition=reinterpret_cast<RoundPosition>(first+5+offset);
    writeCall(first,reinterpret_cast<uintptr_t>(&SetMortarRoundPosition));
    writeCall(last,reinterpret_cast<uintptr_t>(&SetMortarRoundPosition));
    writeCall(setter+4,reinterpret_cast<uintptr_t>(stub));
    VirtualProtect(setter,sizeof velocityCode,velocityProtection,&velocityProtection);
    VirtualProtect(first,span,spawnProtection,&spawnProtection);
    FlushInstructionCache(GetCurrentProcess(),first,span);
    FlushInstructionCache(GetCurrentProcess(),setter,sizeof velocityCode);
    return true;
}
static bool InstallMortarReload(uintptr_t base,bool attachment,MortarPawn pawn,MortarLookup lookup,uintptr_t manager) {
    if(!attachment || !mortarType || !mortarPose.shell.weaponKey || !manual_pistol::supported || !pawn || !lookup || !manager)return false;
    constexpr uint32_t first=0x0019b3aa,second=0x0019b467;
    constexpr uint8_t firstCall[]={0xe8,0xe1,0x06,0xff,0xff};
    constexpr uint8_t secondCall[]={0xe8,0x24,0x06,0xff,0xff};
    constexpr uint32_t launchCall=0x0019dd68;
    constexpr uint8_t launchBytes[]={0xe8,0x33,0xee,0xff,0xff};
    constexpr uint32_t replaceCall=0x0019d4e1;
    constexpr uint8_t replaceBytes[]={0xe8,0xda,0xdc,0xff,0xff};
    if(!gameaddr::LocalMatch(base,first,firstCall,sizeof firstCall)
        || !gameaddr::LocalMatch(base,second,secondCall,sizeof secondCall)
        || !gameaddr::LocalMatch(base,launchCall,launchBytes,sizeof launchBytes)
        || !gameaddr::LocalMatch(base,replaceCall,replaceBytes,sizeof replaceBytes))return false;
    auto* enter=reinterpret_cast<uint8_t*>(gameaddr::LocalAddress(base,0x10000000+first));
    auto* leave=reinterpret_cast<uint8_t*>(gameaddr::LocalAddress(base,0x10000000+second));
    auto* launch=reinterpret_cast<uint8_t*>(gameaddr::LocalAddress(base,0x10000000+launchCall));
    auto* replace=reinterpret_cast<uint8_t*>(gameaddr::LocalAddress(base,0x10000000+replaceCall));
    const size_t span=leave-enter+5;
    DWORD protection,launchProtection,replaceProtection;
    if(!VirtualProtect(enter,span,PAGE_EXECUTE_READWRITE,&protection))return false;
    if(!VirtualProtect(launch,5,PAGE_EXECUTE_READWRITE,&launchProtection)) {
        VirtualProtect(enter,span,protection,&protection);
        return false;
    }
    if(!VirtualProtect(replace,5,PAGE_EXECUTE_READWRITE,&replaceProtection)) {
        VirtualProtect(launch,5,launchProtection,&launchProtection);
        VirtualProtect(enter,span,protection,&protection);
        return false;
    }
    mortarPawn=pawn;mortarLookup=lookup;mortarManager=manager;
    int32_t launchOffset;
    memcpy(&launchOffset,launch+1,4);
    mortarLaunch=reinterpret_cast<MortarLaunch>(launch+5+launchOffset);
    memcpy(&launchOffset,replace+1,4);
    mortarReplaceRound=reinterpret_cast<MortarLaunch>(replace+5+launchOffset);
    constexpr uint8_t shellAttach[]={0x83,0xec,0x0c,0x53,0x55,0x56,0x57,0x8b,0xf9,0x8b,0x4f,0x40};
    constexpr uint8_t shellAttachCall[]={0xe8,0x0b,0xdf,0xff,0xff};
    if(gameaddr::LocalMatch(base,0x0019bbb0,shellAttach,sizeof shellAttach)
        && gameaddr::LocalMatch(base,0x0019dca0,shellAttachCall,sizeof shellAttachCall))
        mortarAttachRound=reinterpret_cast<MortarLaunch>(gameaddr::LocalAddress(base,0x1019bbb0));
    const auto replacement=uint32_t(reinterpret_cast<uintptr_t>(&LaunchMortarRound)-reinterpret_cast<uintptr_t>(launch+5));
    memcpy(launch+1,&replacement,4);
    const auto completed=uint32_t(reinterpret_cast<uintptr_t>(&CompleteMortarShot)-reinterpret_cast<uintptr_t>(replace+5));
    memcpy(replace+1,&completed,4);
    for(auto* site:{enter,leave}) {
        const auto relative=uint32_t(reinterpret_cast<uintptr_t>(&MortarNativeDebit)-reinterpret_cast<uintptr_t>(site+5));
        memcpy(site+1,&relative,sizeof relative);
    }
    VirtualProtect(enter,span,protection,&protection);
    VirtualProtect(replace,5,replaceProtection,&replaceProtection);
    VirtualProtect(launch,5,launchProtection,&launchProtection);
    FlushInstructionCache(GetCurrentProcess(),enter,span);
    FlushInstructionCache(GetCurrentProcess(),launch,5);
    FlushInstructionCache(GetCurrentProcess(),replace,5);
    return true;
}
static bool ReadAmmo(const Owner& o,uint8_t*& props,int& clip,int& capacity,int& reserve) {
    props=*(uint8_t**)(o.controller+4);
    if(!manual_pistol::Readable(props,0xA8))return false;
    clip=*(int*)(o.controller+0x20);capacity=*(int*)(props+0x8C);
    if(capacity<=0||capacity>1000||clip<0||clip>capacity)return false;
    reserve=manual_pistol::reserve(o.controller+8,nullptr,props+0x88);
    return reserve>=0;
}
static uint8_t* SpasCaseStrategy(const Owner& owner) {
    if(!manual_pistol::Readable(owner.controller,0x58))return nullptr;
    auto* strategy=*(uint8_t**)(owner.controller+0x54);
    if(!manual_pistol::Readable(strategy,0x74) || *(uint8_t**)(strategy+0x40)!=owner.weapon
        || *(const int*)(strategy+0x58)<0 || !*(uint8_t**)(strategy+0x70))return nullptr;
    return strategy;
}
static void __fastcall HookBulletCase(void* strategy,void* edx) {
    Owner owner;
    const Rig* rig=nullptr;
    if(!manualSpasPump.load() || !manual_pistol::Readable(strategy,0x44)
        || *(uint8_t**)(static_cast<uint8_t*>(strategy)+0x40)!=g_curWeapon
        || !Inspect(owner,rig) || rig->kind!=Kind::Spas
        || SpasCaseStrategy(owner)!=strategy)
        originalBulletCase(strategy,edx);
}
static void InstallBulletCase(uintptr_t base,bool knownImage,PatchFn patch) {
    if(!knownImage || !g_pumpSupported)return;
    constexpr unsigned char signature[]={0x55,0x8B,0xEC,0x83,0xE4,0xF0,0x83,0xEC,0x44,
        0x53,0x56,0x57,0x8B,0xF9,0x83,0x7F,0x70,0x00};
    const auto target=base+(gameaddr::Detect()==gameaddr::GOG?0x111280u:0x111F80u);
    if(!manual_pistol::Readable(reinterpret_cast<void*>(target),sizeof signature)
        || memcmp(reinterpret_cast<void*>(target),signature,sizeof signature))return;
    const bool installed=patch(target,signature,6,(void*)&HookBulletCase,(void**)&originalBulletCase);
    LOG("spas-200: native bullet case deferral=%d",installed);
}
static M4 Part(const Owner& o,int index) {
    const auto& p=lease.parts[index];
    // Tick, pose and restoration synchronize edits to this graph. Pose math
    // always starts from native matrices even if an eye is still using a lease.
    return native_throw::Read(lease.owner.bones==o.bones && p.moved?p.original:o.bones[index].model);
}
static bool NativeMortarAttached(const Owner& o) {
    // The authored deployment and reload scenes put the mortar on Pelvis.
    if(!manual_pistol::Readable(o.entity+0x78,4))return false;
    const auto* attachment=*(uint8_t**)(o.entity+0x78);
    if(!manual_pistol::Readable(attachment,0x20))return false;
    const int index=*(const int*)(attachment+0x1c);
    return index==1 && index!=g_slot[12];
}
static fc2vr::mortar::Look ReadMortarLook(const Owner& o) {
    // The stock mortar animation update reads this pawn view block. Its flag
    // selects the effective angle set used for the current camera mode.
    if(!mortarLookSupported || o.pawn!=g_pawn || !manual_pistol::Readable(o.pawn,0x14))return {};
    const auto* data=*(const uint8_t**)(o.pawn+0x10);
    if(!manual_pistol::Readable(data,0x330))return {};
    const auto* state=data+0x2d0;
    const auto* look=reinterpret_cast<const float*>(state+((state[4]&4)?0x54:0x38));
    const float pitch=look[0],yaw=look[2];
    if(!std::isfinite(pitch) || std::fabs(pitch)>1.58f || !std::isfinite(yaw) || std::fabs(yaw)>7.f)return {};
    return {pitch,yaw,true};
}
static M4 RotateAround(const M4& pose,const M4& rotation,Vec3 pivot) {
    // Subtract the pivot before multiplication to retain precision far from origin.
    auto relative=pose;
    Put3(relative.m[3],Subtract(Read3(pose.m[3]),pivot));
    auto result=Mul(relative,rotation);
    Put3(result.m[3],Add(Read3(result.m[3]),pivot));
    return result;
}
static MortarModel AimMortar(const Entry& entry,const fc2vr::mortar::Look& look) {
    auto output=entry.mortarModel;
    if(!look.valid || !entry.mortarNeutral.valid)return output;
    constexpr float maxVisualTilt=.523599f;
    const float yaw=std::remainder(look.yaw-entry.mortarNeutral.yaw,6.283185f);
    const float tilt=std::clamp(look.pitch-entry.mortarNeutral.pitch,-maxVisualTilt,maxVisualTilt);
    if(std::fabs(yaw)<.0001f && std::fabs(tilt)<.0001f)return output;
    const float up[]{0,0,1};
    const auto traverse=RotMat(up,yaw);
    // The planted model can have a different heading from the view used to
    // seed native aim. Elevate in the actual tube's vertical plane.
    const auto sweptMouth=Mul(output.mouth,traverse);
    const auto forward=Read3(sweptMouth.m[1]);
    const float span=std::hypot(forward.x,forward.y);
    const float right[]{span>.001f?forward.y/span:std::cos(look.yaw),
        span>.001f?-forward.x/span:std::sin(look.yaw),0};
    constexpr float maxPitch=1.54f;
    const float restingPitch=std::atan2(forward.z,span);
    auto poseTilt=std::clamp(tilt,std::min(0.f,-maxPitch-restingPitch),std::max(0.f,maxPitch-restingPitch));
    const auto aim=Mul(traverse,RotMat(right,poseTilt));
    output.world=RotateAround(output.world,aim,entry.mortarContact);
    output.mouth=RotateAround(output.mouth,aim,entry.mortarContact);
    M4 inverse;
    if(Inv(output.world,inverse)) {
        const auto resting=Mul(output.plate,entry.mortarModel.world);
        const auto flat=RotateAround(resting,RotMat(resting.m[2],yaw),entry.mortarContact);
        output.plate=Mul(flat,inverse);
    }
    return output;
}
static void PlaceMortar(Entry& entry,const Owner& o,const Frame& f,const M4& world,std::uint64_t now) {
    using namespace fc2vr::presentation::arm_detail;
    auto& placement=entry.mortar;
    const auto* strategy=MortarStrategy(o);
    const bool held=f.rSqueeze>.35f;
    const bool attached=NativeMortarAttached(o);
    const float scale=std::clamp(f.worldScale,.7f,1.4f);
    float ground[3]{},normal[3]{};
    bool onGround=false;
    M4 modelBasis{},plateBasis{};
    const float handBelowHead=f.headO[1]-f.gripO[1];
    if(strategy && held && !placement.requested && handBelowHead>=.38f*scale) {
        const float up[]{0,0,1};
        const float heading=std::atan2(-f.game.F.x,f.game.F.y);
        modelBasis=Mul(AsM4(mortarPose.basis),RotMat(up,heading));
        plateBasis=Mul(AsM4(mortarPose.bones[3]),modelBasis);
        const auto mouth=Mul(AsM4(mortarPose.bones[4]),modelBasis);
        const auto rise=Subtract(Read3(mouth.m[3]),Read3(plateBasis.m[3]));
        const auto wrist=f.game.Position(Read3(f.gripO));
        // Project the deployed tube from the tracked hand. The native carry
        // animation can still be rotating or moving its plate at contact.
        const float start[]{wrist.x-rise.x,wrist.y-rise.y,wrist.z+.12f*scale},down[]{0,0,-1};
        const float reach=std::clamp(rise.z,.25f,.75f)+.24f*scale;
        onGround=GroundRayEx(start,down,reach,ground,normal,nullptr,0x5BF,g_playerEntR)
            && normal[2]>.68f && wrist.z>=ground[2]-.06f*scale;
    }
    const auto before=placement;
    placement.Update(strategy!=nullptr,held,strategy&&strategy[0x78],attached,
        scale,f.game.P,onGround,ground[2],now);
    if(!before.requested && placement.requested) {
        const auto contact=Read3(ground);
        auto& model=entry.mortarModel;
        entry.mortarContact=contact;
        entry.mortarNeutral={};entry.mortarLook={};
        entry.mortarSettleAt=0;entry.mortarAim={};entry.mortarSeatAt=0;
        entry.previousRoundAt=0;
        entry.mortarSeatAttachment=nullptr;
        const auto carryRoot=Part(o,0);
        M4 carryInverse;
        entry.carriedMortar=Mul(carryRoot,world);
        if(native_throw::Rigid(entry.carriedMortar) && Inv(carryRoot,carryInverse)) {
            bool carryValid=true;
            for(int i=0;i<MortarBones;++i) {
                auto& bone=entry.carriedMortarBones[i];
                bone=Mul(Part(o,i),carryInverse);
                carryValid=carryValid && native_throw::Rigid(bone);
            }
            if(carryValid)entry.mortarSettleAt=now;
        }
        model.world=modelBasis;
        Put3(model.world.m[3],Subtract(contact,Read3(plateBasis.m[3])));
        model.mouth=Mul(AsM4(mortarPose.bones[4]),model.world);
        const auto floor=Scale(Read3(normal),1.f/Length(Read3(normal)));
        const auto front=Perpendicular(floor,Read3(plateBasis.m[1]));
        M4 inverse;
        model.plate=AsM4(mortarPose.bones[3]);
        if(Inv(modelBasis,inverse))
            model.plate=Mul(AsM4(Basis(Cross(front,floor),front,floor,Read3(plateBasis.m[3]))),inverse);
        xr::Haptic(1,.56f,.055f);
        LOG("mortar: anchored baseplate %.2f %.2f %.2f with pre-plant view Z %.2f",
            contact.x,contact.y,contact.z,placement.viewBase.z);
    }
    if(before.requested!=placement.requested) {
        LOG("mortar: ground request %d (hand below head %.2f, contact %d, native %d)",placement.requested,handBelowHead,onGround,attached);
    }
    if(held && !placement.planted && now-entry.mortarTraceAt>=1000) {
        entry.mortarTraceAt=now;
        LOG("mortar: held hand-low %.2f contact=%d requested=%d native flag=%d pelvis=%d",
            handBelowHead,onGround,placement.requested,strategy && strategy[0x78],attached);
    }
    if(before.planted!=placement.planted) {
        entry.mortarNeutral=placement.planted?ReadMortarLook(o):fc2vr::mortar::Look{};
        entry.mortarLook=entry.mortarNeutral;
        LOG("mortar: verified native ground attachment %d",placement.planted);
    }
}

static void MortarPlacementPose(const Entry& entry,Visual& next,std::uint64_t now) {
    using namespace fc2vr::presentation;
    next.mortarModel=AimMortar(entry,entry.mortarLook);
    for(int i=0;i<MortarBones;++i)
        next.mortarBones[i]=i==3?next.mortarModel.plate:AsM4(mortarPose.bones[i]);
    constexpr std::uint64_t settleMs=160;
    const auto started=entry.mortarSettleAt;
    if(!started || now<started || now-started>=settleMs)return;
    const float weight=GripEase(float(now-started)/settleMs);
    auto blend=[weight](const M4& from,const M4& to) {
        return AsM4(fc2vr::presentation::hold_detail::Blend(AsMatrix(from),AsMatrix(to),weight));
    };
    next.mortarModel.world=blend(entry.carriedMortar,next.mortarModel.world);
    for(int i=0;i<MortarBones;++i)
        next.mortarBones[i]=blend(entry.carriedMortarBones[i],next.mortarBones[i]);
    next.mortarModel.plate=next.mortarBones[3];
    next.mortarModel.mouth=Mul(next.mortarBones[4],next.mortarModel.world);
}

static bool ReadMortarFlight(const Owner& owner,const uint8_t* strategy,fc2vr::mortar::Flight& flight) {
    const auto* data=*(const uint8_t**)(owner.pawn+0x10);
    const auto* props=*(const uint8_t**)(strategy+0x50);
    if(!manual_pistol::Readable(data,0x198) || !manual_pistol::Readable(props,0xa8))return false;
    const auto* state=data+0x140;
    const float pitch=*(const float*)(state+((state[4]&4)?0x54:0x38));
    const auto* pair=reinterpret_cast<const float*>(props+(strategy[0x79]?0x98:0x88));
    // Dunia interpolates from the second distance/time pair at the first pitch endpoint.
    return fc2vr::mortar::SelectFlight(pitch,*(const float*)(props+0x38),*(const float*)(props+0x3c),
        {pair[2],pair[3]},{pair[0],pair[1]},flight);
}

static void SampleMortarAim(Entry& entry,Vec3 destination,float distance,std::uint64_t now) {
    auto& aim=entry.mortarAim;
    if(aim.sampled && now>=aim.sampled && now-aim.sampled<fc2vr::mortar::AimProbeMs)return;
    aim.Sample(now,false);
    const float start[]{destination.x,destination.y,entry.mortarContact.z+80.f};
    const float down[]{0,0,-1};
    float hit[3]{},normal[3]{};
    if(GroundRayEx(start,down,160.f,hit,normal,nullptr,0x5BF,g_playerEntR) && normal[2]>.25f
        && std::isfinite(hit[0]) && std::isfinite(hit[1]) && std::isfinite(hit[2])) {
        aim.Sample(now,true,{distance,hit[2]});
    }
}

static void UpdateMortarAimPoint(Entry& entry,Visual& next,const uint8_t* strategy,std::uint64_t now) {
    if(!mortarShotSupported || !mortarRangeSupported || !strategy || !entry.mortar.planted || !entry.mortarLook.valid)return;
    fc2vr::mortar::Flight flight;
    if(!ReadMortarFlight(next.owner,strategy,flight))return;
    const auto axis=Read3(next.mortarModel.mouth.m[1]);
    const auto lip=Read3(next.mortarModel.mouth.m[3]);
    const float span=std::hypot(axis.x,axis.y);
    if(!std::isfinite(span) || span<.001f)return;
    const Vec3 heading{axis.x/span,axis.y/span,0};
    SampleMortarAim(entry,Add(lip,Scale(heading,flight.distance)),flight.distance,now);
    const bool haveTerrain=entry.mortarAim.Visible(now);
    const auto estimate=haveTerrain?entry.mortarAim.Estimate(now)
        :fc2vr::mortar::AimEstimate{flight.distance,entry.mortarContact.z};
    auto target=Add(lip,Scale(heading,estimate.distance));
    target.z=estimate.ground;
    // The projectile and the dot use the same aim solution, including its easing.
    next.mortarShot=fc2vr::mortar::PlanShot(Add(lip,Scale(axis,.04f)),target,flight.seconds);
    next.mortarAimPoint=Add(target,{0,0,.025f});
    next.mortarAimHit=haveTerrain && next.mortarShot.valid;
}

static bool NearMortarMouth(Entry& entry,const M4& held,const M4& mouth,float scale,bool release,std::uint64_t now) {
    const auto center=Read3(held.m[3]);
    // The shell mesh uses +Z for its long axis and the opening uses +Y.
    const auto roundAxis=Read3(held.m[2]),tubeAxis=Read3(mouth.m[1]),lip=Read3(mouth.m[3]);
    const auto delta=Subtract(center,lip);
    const bool fresh=entry.previousRoundAt && now>entry.previousRoundAt && now-entry.previousRoundAt<=60;
    const bool reach=MortarMouth(delta,tubeAxis,roundAxis,scale,release)
        || (fresh && DotProduct(entry.previousRoundAxis,roundAxis)>.9f
            && MortarMouthSweep(Subtract(entry.previousRoundCenter,lip),delta,tubeAxis,roundAxis,scale,release));
    if(now!=entry.previousRoundAt) {
        entry.previousRoundCenter=center;
        entry.previousRoundAxis=roundAxis;
        entry.previousRoundAt=now;
    }
    return reach;
}

static M4 MortarSeatPose(const M4& from,const M4& mouth,float progress) {
    using namespace fc2vr::presentation;
    const auto fromAxis=Read3(from.m[2]),axis=Read3(mouth.m[1]);
    const auto lip=Read3(mouth.m[3]);
    // Turn the held frame through the shortest arc to preserve its roll.
    const auto finalAxis=DotProduct(fromAxis,axis)<0?Scale(axis,-1.f):axis;
    const auto turn=arm_detail::Cross(fromAxis,finalAxis);
    const float sine=std::sqrt(DotProduct(turn,turn));
    auto aligned=from;
    if(sine>.0001f) {
        const float normal[]{turn.x/sine,turn.y/sine,turn.z/sine};
        aligned=Mul(from,RotMat(normal,std::atan2(sine,DotProduct(fromAxis,finalAxis))));
    }
    constexpr float seatedDepth=-.24f;
    const float entryDepth=std::max(seatedDepth,DotProduct(Subtract(Read3(from.m[3]),lip),axis));
    constexpr float alignTime=.4f;
    Put3(aligned.m[3],Add(lip,Scale(axis,entryDepth)));
    if(progress<=alignTime)
        return AsM4(fc2vr::presentation::hold_detail::Blend(AsMatrix(from),AsMatrix(aligned),GripEase(progress/alignTime)));
    const float slide=GripEase((progress-alignTime)/(1.f-alignTime));
    Put3(aligned.m[3],Add(lip,Scale(axis,entryDepth+(seatedDepth-entryDepth)*slide)));
    return aligned;
}
static M4 Moving(const Owner& o,const Motion& motion,float fraction) {
    auto original=Part(o,motion.bone);
    if(!fraction)return original;
    const float axis[]={motion.axis.x,motion.axis.y,motion.axis.z};
    auto out=Mul(RotMat(axis,motion.angle*fraction),original);
    const auto root=Part(o,0);
    const auto delta=Scale(Add(Add(Scale(Read3(root.m[0]),motion.shift.x),Scale(Read3(root.m[1]),motion.shift.y)),
        Scale(Read3(root.m[2]),motion.shift.z)),fraction);
    Put3(out.m[3],Add(Read3(out.m[3]),delta));
    return out;
}
static M4 Seat(const Owner& o,const Rig& rig,int slot,float fraction) {
    auto seat=Part(o,rig.seatBone+slot);
    if(rig.kind==Kind::Crossbow) {
        // Use the real projectile socket's orientation as well as its origin.
        // The local mesh was centered 22 cm along the original bolt shaft.
        Put3(seat.m[3],Add(Read3(seat.m[3]),Scale(Read3(seat.m[1]),.22f)));
    }
    if(rig.kind==Kind::Flare && fraction>0) {
        M4 inverse;
        if(Inv(Part(o,rig.action.bone),inverse))seat=Mul(Mul(seat,inverse),Moving(o,rig.action,fraction));
    }
    return seat;
}
static void RestoreLocked() {
    const auto& o=lease.owner;
    if(o.bones && manual_pistol::Graph(o) && !IsBadWritePtr(o.bones,o.count*sizeof(Bone))) {
        for(int i=0;i<o.count;++i) {
            auto& part=lease.parts[i];auto& bone=o.bones[i];
            if(!part.moved || bone.locked!=1 || memcmp(bone.model,part.written,64))continue;
            memcpy(bone.model,part.original,64);bone.locked=part.locked;
            o.sk[0x30]|=3;
        }
    }
    lease={};writtenBones=nullptr;
}
static void Restore(Bone* filter=nullptr) {
    if(filter&&filter!=writtenBones.load())return;
    AcquireSRWLockExclusive(&lock);
    if(!filter||filter==lease.owner.bones)RestoreLocked();
    ReleaseSRWLockExclusive(&lock);
}
static void PinMortarAttachment(const uint8_t* parentNode,uint8_t* child) {
    if(!child || (child!=mortarAttachment.load() && child!=mortarRoundAttachment.load()))return;
    AcquireSRWLockShared(&lock);
    const auto& v=visual;
    const auto& o=v.owner;
    const bool round=child==v.roundAttachment;
    if(v.mortar.requested && WeaponPresentationAllowed() && o.weapon==g_curWeapon && manual_pistol::Graph(o)
        && xr::InputCurrent(v.stamp,round?0:1) && (round || (child==v.mortarAttachment
        && *(uint8_t**)(o.entity+0x78)==child))
        && manual_pistol::Readable(parentNode,0xc6) && manual_pistol::Readable(child,0xc0)
        && (!round || *(int*)(child+0x1c)==g_slot[20])
        && !IsBadWritePtr(child+0x40,64)) {
        auto* parent=*(Handle**)(child+0x18);
        auto* parentOwner=*(Handle* const*)(parentNode+8);
        M4 inverse;
        if(native_throw::Entity(parent) && parent->ent==g_playerEntR
            && native_throw::Entity(parentOwner) && parentOwner->ent==parent->ent
            && Inv(native_throw::Read(child+0x80),inverse)) {
            // The precise native publisher adds the parent's full world
            // translation after composing the offset with this bone matrix.
            const auto origin=parentNode[0xc5]?Read3(reinterpret_cast<const float*>(parent->ent+0x60)):Vec3{};
            auto target=round?v.roundWorld:v.mortarModel.world;
            if(round && !v.roundSeating) {
                // Follow the live parent bone that the native attachment just
                // resolved, in its own origin convention, with the grip offset.
                target=Mul(AsM4(mortarPose.shell.wrist),native_throw::Read(child+0x40));
            } else Put3(target.m[3],Subtract(Read3(target.m[3]),origin));
            if(fc2vr::presentation::detail::Affine(AsMatrix(target))) {
                const auto relative=Mul(inverse,target);
                memcpy(child+0x40,relative.m,64);
                if(!round && !mortarPinReported.exchange(true))
                    LOG("mortar: pinned native attachment on bone %d with origin %.2f %.2f %.2f",
                        *(int*)(child+0x1c),origin.x,origin.y,origin.z);
                if(round && !v.roundSeating && !mortarRoundPinReported.exchange(true))
                    LOG("mortar: fitted shell applied on left wrist bone %d",*(int*)(child+0x1c));
            }
        }
    }
    ReleaseSRWLockShared(&lock);
}
static void Write(const Owner& o,int index,M4 value) {
    auto& bone=o.bones[index];auto& part=lease.parts[index];
    memcpy(part.original,bone.model,64);part.locked=bone.locked;part.moved=true;
    for(int row=0;row<4;++row)value.m[row][3]=bone.model[4*row+3];
    memcpy(bone.model,value.m,64);memcpy(part.written,value.m,64);bone.locked=1;
}
static void Pose(Bone* bones) {
    if(!bones||bones!=presentedBones.load())return;
    AcquireSRWLockExclusive(&lock);
    const auto& v=visual;const auto& o=v.owner;
    if(v.rig && o.weapon==g_curWeapon && o.bones==bones && xr::InputCurrent(v.stamp,1)
        && manual_pistol::Graph(o) && !IsBadWritePtr(bones,o.count*sizeof(Bone))) {
        if(lease.owner.bones)RestoreLocked();
        lease.owner=o;
        const auto& rig=*v.rig;
        if(rig.kind==Kind::Mortar && v.mortar.requested) {
            for(int i=0;i<MortarBones;++i)Write(o,i,v.mortarBones[i]);
        }
        if(rig.kind==Kind::Crossbow) {
            const auto root=Part(o,0);
            int bone=2;
            for(const auto& bind:fc2vr::crossbow_attachment::StringBinds) {
                M4 part;memcpy(part.m,bind.model,sizeof part.m);
                part.m[3][1]+=bind.slide*fc2vr::crossbow_loading::DrawTravel*(1.f-v.boltDraw);
                Write(o,bone++,Mul(part,root));
            }
        }
        if(rig.action.bone>=0 && v.fraction>0) {
            if(rig.kind==Kind::Flare)Write(o,rig.seatBone,Seat(o,rig,0,v.fraction));
            Write(o,rig.action.bone,Moving(o,rig.action,v.fraction));
            if(rig.latch.bone>=0)Write(o,rig.latch.bone,Moving(o,rig.latch,v.fraction));
        }
        M4 inverse,oldAmmo;
        if(BeltFed(rig.kind)) {
            const int first=rig.kind==Kind::Pkm?8:1;
            if(v.hideAmmo) {
                for(int i=first;i<first+10;++i) {
                    auto part=Part(o,i);
                    for(int row=0;row<3;++row)Put3(part.m[row],{});
                    Write(o,i,part);
                }
                auto box=Part(o,rig.ammoBone);
                for(int row=0;row<3;++row)Put3(box.m[row],{});
                Write(o,rig.ammoBone,box);
            } else if(v.beltAvailable) {
                for(int i=4;i<10;++i) {
                    auto part=Part(o,first+i);
                    Put3(part.m[3],Add(Read3(part.m[3]),Scale(v.beltOffset,float(i-3)/6)));
                    Write(o,first+i,part);
                }
            }
        }
        if(rig.ammoBone>=0 && v.showNative && Inv(native_throw::Read(o.gfx+0x170),inverse)) {
            const auto installed=Part(o,rig.ammoBone);
            const auto placed=Mul(v.target,inverse);
            if((rig.kind==Kind::Pkm||rig.kind==Kind::M249) && Inv(installed,oldAmmo)) {
                const auto delta=Mul(oldAmmo,placed);
                const int first=rig.kind==Kind::Pkm?8:1;
                for(int i=first;i<first+10;++i)Write(o,i,Mul(Part(o,i),delta));
            }
            Write(o,rig.ammoBone,placed);
        }
        o.sk[0x30]|=3;writtenBones=bones;
    }
    ReleaseSRWLockExclusive(&lock);
}
static void PublishMortarPose(uint8_t* gfx) {
    if(!gfx || gfx!=g_wGfx || !mortarAttachment.load())return;
    Pose(presentedBones.load());
    if(!IsBadWritePtr(gfx+0x3c,1))gfx[0x3c]|=1;
}
static void Reset(bool restore) {
    mortarAttachment=nullptr;mortarRoundAttachment=nullptr;mortarPinReported=false;
    mortarAmmoCycle=0;
    ClearMortarRound(restore);
    AcquireSRWLockExclusive(&lock);
    if(restore)RestoreLocked();
    else {lease={};writtenBones=nullptr;}
    mortarDrop={};
    visual={};presentedBones=nullptr;
    if(current)current->cycle.Cancel();
    if(current){current->bolt.CancelContact();current->boltGrabAt=0;}
    if(current)current->flick={};
    if(current){current->mortar={};current->mortarGripSample={};current->mortarCycleAt=0;}
    current=nullptr;
    if(!restore)for(auto& entry:entries)entry={};
    if(!restore){nativeButtonOwner={};nativeButtonUntil=0;}
    ReleaseSRWLockExclusive(&lock);
}
static float Distance(Vec3 a,Vec3 b) {
    const auto gap=Subtract(a,b);
    return std::sqrt(DotProduct(gap,gap));
}
static bool NearAction(const Visual& v,Vec3 position,float scale) {
    if(!v.actionAvailable)return false;
    const float reach=v.rig->actionReach*scale;
    const auto offset=Subtract(position,v.actionPivot);
    const auto span=Subtract(v.actionContact,v.actionPivot);
    const float along=std::clamp(DotProduct(offset,span)/std::max(.001f,DotProduct(span,span)),0.f,1.f);
    return Distance(position,Add(v.actionPivot,Scale(span,along)))<reach;
}
static bool Active(const Visual& v,const Frame& f,int hand) {
    return v.rig && (v.rig->kind!=Kind::Crossbow || crossbow_reload::Active())
        && v.owner.weapon==g_curWeapon && v.owner.weapon==f.weapon
        && fc2vr::authority::Fresh(v.stamp,f.source,GetTickCount64(),hand) && xr::InputCurrent(f.source,hand);
}
static const NativePistolPose* PlantedWrist(const Frame& f,const float* origin,M4& wrist,bool* trackHands=nullptr) {
    const auto& pose=mortarPose.rightGrip;
    if(trackHands)*trackHands=false;
    if(!f.weapon || !f.handValid || !f.handAuthority || f.handSynth
        || f.rSqueeze<=.35f || f.map || f.phone)return nullptr;
    AcquireSRWLockShared(&lock);
    const bool active=visual.mortar.requested && Active(visual,f,1);
    if(trackHands)*trackHands=active; // v1 also needs its left wrist for the native seating test.
    const bool planted=active && visual.mortar.planted && pose.weaponKey;
    if(planted)wrist=Mul(AsM4(pose.wrist),visual.mortarModel.mouth);
    ReleaseSRWLockShared(&lock);
    if(!planted || !native_throw::Rigid(wrist))return nullptr;
    for(int k=0;k<3;++k)wrist.m[3][k]-=origin[k];
    return &pose;
}
static bool Pumping(const Visual& v) {
    return v.rig && v.rig->kind==Kind::Spas && v.grip==Grip::Action;
}
static bool Wrist(const Frame& f,const M4& right,const float* origin,M4& left) {
    AcquireSRWLockShared(&lock);const auto v=visual;ReleaseSRWLockShared(&lock);
    if(!v.wristLocked||f.lSqueeze<=.35f||!f.leftAuthority||f.leftSynth||!Active(v,f,0)
        ||(f.twoHand&&!Pumping(v)))return false;
    left=Mul(v.wristRelative,right);
    if(f.twoHand)return true;
    const auto tracked=Subtract(f.game.Position(Read3(f.lgripO)),Read3(origin));
    return Distance(tracked,Read3(left.m[3]))<.29f*std::clamp(f.worldScale,.7f,1.4f);
}
static const NativePistolPose* HandPose(const Frame& f,float* amount=nullptr) {
    if(f.lSqueeze<=.35f || !f.leftAuthority || f.leftSynth)return nullptr;
    AcquireSRWLockShared(&lock);const auto v=visual;ReleaseSRWLockShared(&lock);
    if(!Active(v,f,0)||v.grip==Grip::Free||(f.twoHand&&!Pumping(v)&&v.rig->kind!=Kind::Crossbow))return nullptr;
    if(v.rig->kind==Kind::Crossbow) {
        if(amount)*amount=v.boltGrabAt?fc2vr::presentation::ChargingGripBlend(GetTickCount64()-v.boltGrabAt):1.f;
        return &crossbowGrip;
    }
    if(v.grip==Grip::Ammo && v.rig->kind==Kind::Spas)
        if(const auto* shell=NativeShellPose())return shell;
    if(v.rig->kind==Kind::Mortar)return &mortarPose.shell;
    return poses.Find(v.grip==Grip::Action?v.rig->actionPose:v.rig->ammoPose);
}
static bool Claims(const Frame& f) {
    if(f.lTrigger>=.15f || !f.leftAuthority || f.leftSynth)return false;
    AcquireSRWLockShared(&lock);const auto v=visual;ReleaseSRWLockShared(&lock);
    if(!Active(v,f,0))return false;
    const auto hand=f.game.Position(Read3(f.lgripO));
    const auto scale=std::clamp(f.worldScale,.7f,1.4f);
    return v.grip!=Grip::Free || NearAction(v,hand,scale)
        || (v.boxAvailable && Distance(v.boxContact,hand)<BoxGrabReach*scale)
        || (v.beltAvailable && Distance(v.beltContact,hand)<BeltGrabReach*scale)
        || (v.rack && fc2vr::launchers::BehindNeck(hand,fc2vr::launchers::BackRoundPose(f,f.leftHanded),f.worldScale,v.rig->kind==Kind::Mortar,f.leftHanded));
}
static bool Busy(bool retainForegrip=false) {
    AcquireSRWLockShared(&lock);
    const bool busy=visual.rig && visual.owner.weapon==g_curWeapon && visual.grip!=Grip::Free
        && !(retainForegrip && Pumping(visual));
    ReleaseSRWLockShared(&lock);return busy;
}
static bool PouchAvailable() {
    AcquireSRWLockShared(&lock);
    const bool pouch=visual.pouch && visual.owner.weapon==g_curWeapon;
    ReleaseSRWLockShared(&lock);return pouch;
}
static bool NativeButton(const Owner& o) {
    AcquireSRWLockShared(&lock);
    const bool allowed=manual_pistol::Same(nativeButtonOwner,o) && GetTickCount64()<nativeButtonUntil;
    ReleaseSRWLockShared(&lock);
    return allowed;
}
static bool Owns(void* controller) {
    Owner o;const Rig* rig=nullptr;
    if(!Inspect(o,rig)||(controller&&controller!=o.controller))return false;
    // A stock animation can finish a refill independently of the automatic
    // empty-clip query. The explicit reload button still owns its requested cycle.
    if(rig->kind==Kind::Crossbow)return controller && crossbow_reload::ManualOnly(o.weapon) && !NativeButton(o);
    auto props=*(uint8_t**)(o.controller+4);
    return manual_pistol::Readable(props,0xA8) && *(int*)(props+0x8C)>0 && *(int*)(props+0x8C)<=1000
        && !NativeButton(o);
}
static bool PresentationPart(uint8_t* gfx,int bone,fc2vr::presentation::ReloadAmmoPresentation& out) {
    AcquireSRWLockShared(&lock);
    const auto& v=visual;
    const bool match=v.rig && gfx==v.owner.gfx && v.owner.weapon==g_curWeapon && xr::InputCurrent(v.stamp,1)
        && v.showNative;
    if(!match) { ReleaseSRWLockShared(&lock);return false; }
    const auto kind=v.rig->kind;
    const int box=v.rig->ammoBone,first=kind==Kind::Pkm?8:1;
    const bool beltBox=BeltFed(kind) && (bone==box || (bone>=first && bone<first+10));
    const bool shell=bone==box && (kind==Kind::Spas || kind==Kind::Flame);
    if(beltBox || shell) {
        auto relative=fc2vr::presentation::Identity();
        M4 inverse;
        if(beltBox && bone!=box) {
            if(!Inv(Part(v.owner,box),inverse)) { ReleaseSRWLockShared(&lock);return false; }
            relative=AsMatrix(Mul(Part(v.owner,bone),inverse));
        }
        out={};out.active=out.visible=true;out.held=v.grip==Grip::Ammo || v.grip==Grip::OldBox;
        const auto& grip=poses.Find(v.rig->ammoPose)->wrist;
        out.grip=beltBox?(out.held?fc2vr::presentation::Multiply(relative,grip):relative):grip;
        out.beltBox=beltBox;
        out.specialBack=v.rig->shoulder;
        out.pouch=v.pouchPose;
    }
    ReleaseSRWLockShared(&lock);
    return beltBox || shell;
}
static void AddProp(Visual& next,const M4& world,int kind=-1,bool seatedBolt=false) {
    if(next.count>=5||!native_throw::Rigid(world))return;
    auto& prop=next.props[next.count++];
    memcpy(prop.matrix,world.m,64);
    prop.seatedBolt=seatedBolt;
    prop.kind=kind>=0?kind:(next.rig->kind==Kind::Crossbow?12:next.rig->kind==Kind::Mortar && next.mortarType==1?9:int(next.rig->kind));
}
static void DrawBlueSeat(Visual& next,const M4& pose) {
    // The packaged mesh stores retail (x,y,z) as (x,z,-y). Undo that basis
    // conversion when drawing it in the final native hand attachment frame.
    auto mesh=pose;
    Put3(mesh.m[1],Read3(pose.m[2]));
    Put3(mesh.m[2],Scale(Read3(pose.m[1]),-1.f));
    AddProp(next,mesh,int(Kind::Mortar));
}
static bool ResolveMortarRound(const uint8_t* strategy,int type) {
    if(!strategy || (type!=0 && type!=1))return false;
    const auto* ids=MortarRoundIds(strategy,type);
    if(mortarRound.handle && (mortarRound.strategy!=strategy
        || ids[0]!=mortarRound.handle->idLo || ids[1]!=mortarRound.handle->idHi
        || LeftRoundAttachment(mortarRound.handle)!=mortarRound.attachment))
        ClearMortarRound(true);
    if(!mortarRound.handle) {
        auto* object=LookupMortarRound(strategy,type);
        auto* node=LeftRoundAttachment(object);
        if(node) {
            auto* gfx=static_cast<uint8_t*>(GetComp(object->ent,0x10FDF1AC));
            mortarRound={object,const_cast<uint8_t*>(strategy),node,gfx};
            if(gfx) {Lock();QueueGadgetDepth(gfx,object->ent);Unlock();}
            LOG("mortar: acquired stock hand round type %d",type);
        } else HandleRelease(object);
    }
    return mortarRound.handle!=nullptr;
}
static bool CycleHeldMortarRound(const uint8_t* strategy,int& type) {
    if(!mortarAttachRound || (type!=0 && type!=1))return false;
    auto* selected=reinterpret_cast<int*>(const_cast<uint8_t*>(strategy)+0x80);
    if(IsBadWritePtr(selected,sizeof *selected))return false;
    const int alternate=1-type;
    auto* round=LookupMortarRound(strategy,alternate);
    if(!native_throw::Entity(round)) {HandleRelease(round);return false;}

    *selected=alternate;
    if(!LeftRoundAttachment(round))mortarAttachRound(const_cast<uint8_t*>(strategy),nullptr);
    const bool ready=LeftRoundAttachment(round)!=nullptr;
    HandleRelease(round);
    if(!ready) {*selected=type;return false;}
    type=alternate;
    LOG("mortar: cycled held round to type %d",type);
    return true;
}
static bool SupportFree(const Frame& f,bool pumpGrip) {
    return f.leftValid && f.leftAuthority && !f.leftSynth && (!f.twoHand || pumpGrip) && xr::InputCurrent(f.source,0)
        && !g_climbWas && !g_held[0].active && !g_npc[0].on
        && !controls::PhysicalThrowClaimed(0) && !controls::AmmoPouchAdjusting();
}
static bool InteractionBasis(const M4& root) {
    if(!fc2vr::presentation::detail::Affine(AsMatrix(root)))return false;
    const auto x=Read3(root.m[0]),y=Read3(root.m[1]),z=Read3(root.m[2]);
    const float determinant=x.x*(y.y*z.z-y.z*z.y)+x.y*(y.z*z.x-y.x*z.z)+x.z*(y.x*z.y-y.y*z.x);
    return std::fabs(determinant)>.125f && std::fabs(determinant)<3.375f;
}
static void Tick(const Frame& f) {
    Owner o;const Rig* rig=nullptr;uint8_t* props=nullptr;int clip=0,capacity=0,reserve=0;
    if(!Inspect(o,rig) || o.weapon!=f.weapon || !ReadAmmo(o,props,clip,capacity,reserve)
        || (rig->kind==Kind::Crossbow && capacity!=1)) {
        Reset(!controls::LoadingControls());return;
    }
    if(NativeButton(o)) {
        if(rig->kind==Kind::Crossbow && clip>=capacity) {
            AcquireSRWLockExclusive(&lock);
            if(manual_pistol::Same(nativeButtonOwner,o))nativeButtonUntil=0;
            ReleaseSRWLockExclusive(&lock);
        } else {Reset(true);return;}
    }
    Restore();
    auto& entry=entries[int(rig->kind)-1];
    if(current!=&entry&&current) {
        current->cycle.Cancel();current->flick={};current->mortar={};current->mortarGripSample={};current->mortarCycleAt=0;
        ClearMortarRound(true);
    }
    current=&entry;
    if(!manual_pistol::Same(entry.owner,o)) {
        entry={};entry.owner=o;
        LOG("reload-191: rig=%d ready clip=%d capacity=%d reserve=%d",int(rig->kind),clip,capacity,reserve);
    }
    auto& cycle=entry.cycle;
    if(rig->kind==Kind::Crossbow && !clip)entry.manuallySeatedBolt=false;
    if(rig->kind==Kind::Crossbow && clip>0){entry.bolt.CancelContact();if(cycle.grip==Grip::Ammo)cycle.Suspend();}
    if(rig->kind==Kind::Spas && !manualSpasPump.load()) {
        entry.spentCase=false;
        if(!cycle.emptyCharge)cycle.CancelCharge();
    }
    const bool valid=f.valid && f.headValid && f.headAuthority && f.handAuthority && !f.handSynth
        && xr::InputCurrent(f.source,1) && std::isfinite(f.worldScale) && f.worldScale>.01f;
    const auto world=native_throw::Read(o.gfx+0x170);
    const auto root=Mul(Part(o,0),world);
    M4 invRoot;
    const auto now=GetTickCount64();
    const bool mortar=rig->kind==Kind::Mortar;
    const bool heldMortar=mortar && cycle.grip==Grip::Ammo;
    const auto& lastGrip=entry.mortarGripSample;
    const auto heldPress=lastGrip.supportSqueeze;
    const bool sameGripContext=heldMortar && entry.mortarRoom==f.roomEpoch
        && fc2vr::authority::SameContext(lastGrip,f.source,1);
    const bool samePress=f.source.supportSqueeze && lastGrip.supportSqueeze==f.source.supportSqueeze;
    const bool currentLeft=f.leftValid && f.leftAuthority && !f.leftSynth && xr::InputCurrent(f.source,0);
    const bool trackedRelease=valid && currentLeft && !f.source.supportSqueeze
        && lastGrip.handGeneration[0]==f.source.handGeneration[0];
    if(heldMortar && (!sameGripContext || (!samePress && !trackedRelease))) {
        cycle.Suspend();entry.mortarCycleAt=0;
    }
    const bool retainGrip=sameGripContext && samePress && entry.mortar.requested && clip==0
        && now>=lastGrip.receivedMs && now-lastGrip.receivedMs<=fc2vr::authority::GripGapMs;
    if(!valid || !InteractionBasis(root) || !Inv(root,invRoot)) {
        if(!retainGrip) {
            if(entry.lastInput && now-entry.lastInput<=500)cycle.Suspend();
            else cycle.Cancel();
            entry.mortarCycleAt=0;
        }
        entry.flick={};entry.mortarSeatAt=0;entry.previousRoundAt=0;
        entry.bolt.CancelContact();entry.boltGrabAt=0;
        entry.mortar.Update(false,false,false,false,1,{},false,0,now);
        mortarRoundAttachment=nullptr;
        heldMortarRoundGraphics=nullptr;
        heldMortarRoundAttachment=nullptr;
        SetMortarRoundVisible(false);
        AcquireSRWLockExclusive(&lock);
        mortarDrop={};
        visual={};presentedBones=nullptr;
        if(rig->kind==Kind::Mortar && entry.mortar.requested) {
            visual.owner=o;visual.rig=rig;visual.mortar=entry.mortar;visual.blocked=true;
        }
        ReleaseSRWLockExclusive(&lock);
        return;
    }
    entry.lastInput=now;
    if(mortar)PlaceMortar(entry,o,f,world,now);
    auto* strategy=mortar?MortarStrategy(o):nullptr;
    int roundType=strategy?*(const int*)(strategy+0x80):0;
    const auto ammoCycle=mortar?mortarAmmoCycle.exchange(0):0;
    const bool jammed=WeaponJammed();
    if(jammed)cycle.Cancel();
    const bool pumpGrip=rig->kind==Kind::Spas && cycle.CanGrabAction(rig->kind,clip,capacity-clip,reserve);
    const bool free=SupportFree(f,pumpGrip || (rig->kind==Kind::Crossbow && cycle.grip==Grip::Ammo)) && !jammed
        && (!mortar || entry.mortar.requested);
    const bool squeeze=f.lSqueeze>(cycle.down?.35f:.60f);
    const bool waitForHand=retainGrip && !currentLeft && entry.mortar.requested && !jammed && !f.twoHand
        && !g_climbWas && !g_npc[0].on && !g_held[0].active && !controls::PhysicalThrowClaimed(0) && !controls::AmmoPouchAdjusting();
    if(rig->kind==Kind::Crossbow) {
        if(cycle.grip==Grip::Ammo && (!free || entry.boltRoom!=f.roomEpoch
            || !fc2vr::authority::SameContext(entry.boltSample,f.source,0)
            || !fc2vr::authority::SameContext(entry.boltSample,f.source,1)
            || entry.boltSample.supportSqueeze!=f.source.supportSqueeze)) {
            cycle.Suspend();
            entry.bolt.CancelContact();
            entry.boltGrabAt=0;
        }
        if(free) {entry.boltSample=f.source;entry.boltRoom=f.roomEpoch;}
    }
    if(mortar && free) {entry.mortarGripSample=f.source;entry.mortarRoom=f.roomEpoch;}
    if(mortar && clip>0 && cycle.grip==Grip::Ammo)cycle.Suspend();
    bool roundReady=mortar && ResolveMortarRound(strategy,roundType);
    if(mortar) {
        if(!waitForHand && (!free || !strategy || clip || cycle.grip!=Grip::Ammo))entry.mortarCycleAt=0;
        else if(ammoCycle && ammoCycle==heldPress)entry.mortarCycleAt=entry.mortarCycleAt?0:now;
        if(!waitForHand && squeeze && entry.mortarCycleAt && now>=entry.mortarCycleAt && roundReady && entry.mortar.planted) {
            if(CycleHeldMortarRound(strategy,roundType)) {
                entry.mortarCycleAt=0;
                entry.previousRoundAt=0;
                roundReady=ResolveMortarRound(strategy,roundType);
                xr::Haptic(0,.42f,.035f);
            } else entry.mortarCycleAt=now+100;
        }
    }
    const auto position=f.game.Position(Read3(f.lgripO));
    const auto local=fc2vr::presentation::PosePoint(AsMatrix(invRoot),position);
    const float scale=std::clamp(f.worldScale,.7f,1.4f);
    const bool armsAllowed=free && (cycle.grip!=Grip::Free || f.lTrigger<.15f);
    const int missing=capacity-clip;
    Visual next;
    next.owner=o;next.rig=rig;next.stamp=f.source;
    if(mortar)next.supportGripSeenMs=entry.mortarGripSample.receivedMs;
    next.mortar=entry.mortar;
    if(mortar) {
        next.mortarType=roundType;
        if(next.mortar.requested) {
            const auto look=next.mortar.planted?ReadMortarLook(o):fc2vr::mortar::Look{};
            if(look.valid) {
                if(!entry.mortarNeutral.valid)entry.mortarNeutral=look;
                entry.mortarLook=look;
            }
            MortarPlacementPose(entry,next,now);
            UpdateMortarAimPoint(entry,next,strategy,now);
            if(manual_pistol::Readable(o.entity+0x78,4))next.mortarAttachment=*(uint8_t**)(o.entity+0x78);
        }
    }
    fc2vr::body_gear::Pouch pouch{};bool nearPouch=false;
    const bool hasPouch=!rig->shoulder && controls::PistolMagazinePouch(pouch,nearPouch);
    next.pouchPose=pouch;
    auto pickup=rig->shoulder?fc2vr::launchers::BackRoundPose(f,f.leftHanded):pouch.world;
    const bool available=cycle.CanTakeAmmo(rig->kind,missing-int(cycle.CountSlots()),reserve-int(cycle.CountSlots()));
    const bool ammoReach=armsAllowed && !f.twoHand && available && (rig->shoulder
        ?fc2vr::launchers::BehindNeck(position,pickup,f.worldScale,mortar):hasPouch&&nearPouch);
    const auto* actionPose=poses.Find(rig->actionPose);
    float travel=0;
    if(actionPose && cycle.CanGrabAction(rig->kind,clip,missing,reserve)) {
        const auto articulated=Mul(Moving(o,rig->action,cycle.fraction),world);
        const auto contact=Mul(AsM4(actionPose->wrist),articulated);
        next.actionAvailable=true;next.actionContact=Read3(contact.m[3]);next.actionPivot=Read3(articulated.m[3]);
    }
    if(rig->travel>0)travel=DotProduct(local,rig->sweep)/rig->travel;
    int slot=-1;
    M4 held;
    const bool haveHeld=(cycle.grip==Grip::Ammo||cycle.grip==Grip::OldBox||(rig->ammoBone<0&&ammoReach))
        && native_throw::BoneWorld(g_slot[20],held);
    if(haveHeld) {
        const auto& grip=rig->kind==Kind::Crossbow?crossbowGrip.wrist:mortar?mortarPose.shell.wrist:poses.Find(rig->ammoPose)->wrist;
        held=Mul(AsM4(grip),held);
    }
    M4 guidedBolt=haveHeld?held:M4{};
    if(rig->kind==Kind::Crossbow) {
        const bool holding=free && squeeze && cycle.grip==Grip::Ammo && haveHeld;
        auto contact=fc2vr::crossbow_loading::Contact{};
        const auto seat=Mul(Seat(o,*rig,0,0),world);
        if(holding)contact=fc2vr::crossbow_loading::RailContact(AsMatrix(held),AsMatrix(seat),scale);
        if(g_c.useDiag) {
            static uint64_t last=0;
            if(now-last>450) {
                last=now;
                const auto rail=f.game.ReferencePosition(Read3(seat.m[3]));
                const auto axis=f.game.ReferenceDirection(Read3(seat.m[1]));
                const auto bolt=haveHeld?f.game.ReferencePosition(Read3(held.m[3])):fc2vr::tracking::Vec3{};
                const auto nose=haveHeld?f.game.ReferenceDirection(Read3(held.m[1])):fc2vr::tracking::Vec3{};
                const auto pocket=f.game.ReferencePosition({pickup[12],pickup[13],pickup[14]});
                LOG("bolt gesture: clip=%d reserve=%d held=%d dock=%d rail=%.3f %.3f %.3f axis=%.3f %.3f %.3f bolt=%.3f %.3f %.3f nose=%.3f %.3f %.3f pouch=%.3f %.3f %.3f",
                    clip,reserve,holding,entry.bolt.docked,rail.x,rail.y,rail.z,axis.x,axis.y,axis.z,
                    bolt.x,bolt.y,bolt.z,nose.x,nose.y,nose.z,pocket.x,pocket.y,pocket.z);
            }
        }
        if(entry.bolt.Sample(holding,contact,f.source.sequence,now))slot=0;
        if(entry.bolt.docked) {
            guidedBolt=seat;
            const float along=fc2vr::crossbow_loading::DrawTravel*(1.f-entry.bolt.progress)*scale;
            Put3(guidedBolt.m[3],Add(Read3(seat.m[3]),Scale(Read3(seat.m[1]),along)));
        } else if(holding)guidedBolt=AsM4(fc2vr::crossbow_loading::GuidePose(AsMatrix(held),AsMatrix(seat),contact.guide));
    }
    if(mortar) {
        // The current model may still be visible while the requested type is streaming.
        if(roundReady && !entry.mortarCycleAt && entry.mortar.planted && free && cycle.grip==Grip::Ammo && haveHeld) {
            if(NearMortarMouth(entry,held,next.mortarModel.mouth,scale,!squeeze,f.source.receivedMs))slot=0;
        } else entry.previousRoundAt=0;
    } else if(haveHeld && rig->kind!=Kind::Crossbow) {
        const auto center=Read3(held.m[3]);
        float best=rig->seatReach*scale;
        const int count=rig->kind==Kind::Mgl?4:1;
        for(int i=0;i<count;++i) {
            if(cycle.staged&(1u<<i))continue;
            const auto seat=Mul(Seat(o,*rig,i,cycle.fraction),world);
            const float distance=Distance(center,Read3(seat.m[3]));
            if(distance<best) {best=distance;slot=i;}
        }
    }
    if(rig->kind==Kind::Flare) {
        const bool canFlick=free && cycle.grip==Grip::Free && !cycle.swingStarted
            && (cycle.Closing()||cycle.CanGrabAction(rig->kind,clip,missing,reserve))
            && f.lSqueeze<.35f && f.lTrigger<.15f && f.rTrigger<.15f;
        if(entry.flick.Update(f.source,canFlick,cycle.Closing(),Scale(Read3(f.aimB),-1.f),Read3(f.aimR)))
            cycle.StartSwing(f.source.receivedMs);
    }
    const bool flicking=cycle.swingStarted!=0;
    Input input{free,squeeze,
        armsAllowed&&!ammoReach&&((pumpGrip&&f.twoHand)||NearAction(next,position,scale)),ammoReach,clip,missing,reserve,
        cycle.grip==Grip::Ammo?slot:-1,travel,f.source.sequence,pumpGrip&&f.twoHand,f.source.receivedMs};
    if(BeltFed(rig->kind) && cycle.Closing()) {
        next.boxContact=Read3(Mul(Part(o,rig->ammoBone),world).m[3]);
        next.boxAvailable=cycle.stage==Stage::Opened && !cycle.boxRemoved;
        input.boxContact=armsAllowed && next.boxAvailable && Distance(position,next.boxContact)<BoxGrabReach*scale;
        input.boxClear=Distance(position,next.boxContact)>BoxPullClear*scale;
        const auto& last=Part(o,rig->kind==Kind::Pkm?17:10);
        const auto tray=Read3(Mul(last,world).m[3]);
        const auto loose=Add(tray,Add(Scale(Read3(root.m[0]),-.12f),Scale(Read3(root.m[2]),.025f)));
        next.beltContact=loose;
        next.beltAvailable=cycle.stage==Stage::Seated;
        input.beltContact=armsAllowed && next.beltAvailable && Distance(position,loose)<BeltGrabReach*scale;
        input.beltAtTray=Distance(position,tray)<BeltTrayReach*scale;
        auto lead=loose;
        if(cycle.grip==Grip::Belt && Distance(position,loose)<.24f*scale)lead=position;
        M4 inv;
        if(Inv(world,inv))next.beltOffset=Subtract(fc2vr::presentation::PosePoint(AsMatrix(inv),lead),Read3(last.m[3]));
    }
    const auto result=waitForHand?Result{}:cycle.Step(rig->kind,input);
    if(rig->kind==Kind::Crossbow && result.pickup)entry.boltGrabAt=now;
    if(mortar && cycle.grip!=Grip::Ammo)entry.mortarCycleAt=0;
    if(BeltFed(rig->kind)) {
        next.hideAmmo=cycle.boxRemoved && !cycle.staged && cycle.grip!=Grip::OldBox && cycle.grip!=Grip::Ammo;
        if(cycle.stage!=Stage::Opened || cycle.boxRemoved)next.boxAvailable=false;
        if(cycle.stage!=Stage::Seated)next.beltAvailable=false;
    }
    bool droppedMortar=false;
    if(result.transfer>0 && manual_pistol::Graph(o)
        && (rig->kind!=Kind::Crossbow || (crossbow_reload::ManualOnly(o.weapon) && !NativeButton(o)
            && ReadAmmo(o,props,clip,capacity,reserve) && capacity==1 && clip==0))) {
        const int moved=Transfer(clip,capacity,reserve,result.transfer,
            [&](int amount){return manual_pistol::debit(o.controller+8,nullptr,props+0x88,amount);},
            [&](int loaded){manual_pistol::setClip(o.weapon,nullptr,loaded);});
        if(moved) {
            clip+=moved;reserve-=moved;ReplanNativeJam(reinterpret_cast<uintptr_t>(o.weapon));
            if(rig->kind==Kind::Crossbow){entry.bolt.CancelContact();entry.manuallySeatedBolt=true;}
            if(mortar && haveHeld && roundReady) {
                // The stock post-shot view timer also locks input. Once another tracked
                // drop has paid for a round, let the next game tick finish that view.
                // Zero would skip the native expiry callback altogether.
                auto* viewTime=reinterpret_cast<float*>(strategy+0x98);
                if(*viewTime>.001f)*viewTime=.001f;
                droppedMortar=true;
                entry.mortarSeatAt=now;
                entry.mortarSeatAttachment=mortarRound.attachment;
                entry.mortarSeatFrom=held;
                entry.mortarSeatType=roundType;
            }
            LOG("reload-190: rig=%d loaded=%d reserve=%d",int(rig->kind),clip,reserve);
        }
        else if(rig->kind==Kind::Spas && !clip)cycle.CancelCharge();
    }
    if(mortar && result.pickup)LOG("mortar: shoulder pickup (native visual ready=%d)",roundReady);
    if(result.pickup||result.actionGrab||result.boxGrab)xr::Haptic(0,.42f,.035f);
    if(result.actionGrab||result.opened||result.closed)
        LOG("reload-192: rig=%d grab=%d open=%d close=%d flick=%d",int(rig->kind),result.actionGrab,result.opened,result.closed,flicking);
    if(result.seat>=0 || result.opened || result.closed || result.racked || result.boxRemoved || result.beltLaid) {
        PlayPistolReloadCue(result.seat>=0?fc2vr::pistol::Cue::Insert:
            result.opened?fc2vr::pistol::Cue::Pull:fc2vr::pistol::Cue::Release);
        xr::Haptic(flicking?1:0,.68f,.05f);
    }
    next.grip=cycle.grip;next.fraction=cycle.fraction;next.staged=cycle.staged;
    next.boltGrabAt=entry.boltGrabAt;
    next.boltDraw=clip>0?1.f:entry.bolt.progress;
    const bool mortarCooling=strategy && *(const float*)(strategy+0x98)>0.f;
    const bool seating=mortar && roundReady && next.mortar.requested && clip>0
        && entry.mortarSeatAttachment==mortarRound.attachment && entry.mortarSeatAt
        && now>=entry.mortarSeatAt && now-entry.mortarSeatAt<MortarSeatMs;
    next.blocked=mortarCooling || seating || (!jammed && (!cycle.CanFire()
        || (mortar && (!entry.mortar.planted || clip==0))));
    const bool canTake=cycle.CanTakeAmmo(rig->kind,capacity-clip-int(cycle.CountSlots()),reserve-int(cycle.CountSlots()));
    next.pouch=free && hasPouch && canTake;
    next.rack=free && rig->shoulder && canTake;
    if(actionPose && cycle.grip==Grip::Action) {
        M4 attached;
        if(manual_pistol::NativeWristOffset(o,attached)) {
            next.wristRelative=Mul(Mul(AsM4(actionPose->wrist),Moving(o,rig->action,cycle.fraction)),attached);
            next.wristLocked=native_throw::Rigid(next.wristRelative);
        }
    }
    if(mortar) {
        const bool showRound=roundReady && next.mortar.requested && (free || waitForHand) && cycle.grip==Grip::Ammo && haveHeld;
        // The blue item's stock attachment can resume a different animation after release.
        // Give its short visual transition one owner for both eyes and retain the release pose.
        const bool blueSeat=entry.mortarSeatType==0 && next.mortar.planted && !showRound && entry.mortarSeatAt
            && now>=entry.mortarSeatAt && now-entry.mortarSeatAt<MortarSeatMs;
        SetMortarRoundVisible(showRound || (seating && !blueSeat));
        if(blueSeat) {
            DrawBlueSeat(next,MortarSeatPose(entry.mortarSeatFrom,next.mortarModel.mouth,
                float(now-entry.mortarSeatAt)/MortarSeatMs));
        } else if(showRound || seating) {
            next.roundAttachment=mortarRound.attachment;
            next.roundSeating=seating;
            next.roundWorld=seating?MortarSeatPose(entry.mortarSeatFrom,next.mortarModel.mouth,
                float(now-entry.mortarSeatAt)/MortarSeatMs):held;
        }
    } else if((cycle.grip==Grip::Ammo||cycle.grip==Grip::OldBox) && haveHeld) {
        if(rig->ammoBone>=0){next.target=held;next.showNative=true;next.hideAmmo=false;}
        else AddProp(next,rig->kind==Kind::Crossbow?guidedBolt:held);
    } else if(cycle.grip==Grip::Free && free && !controls::AmmoPouchAdjusting()
        && cycle.CanTakeAmmo(rig->kind,capacity-clip-int(cycle.CountSlots()),reserve-int(cycle.CountSlots()))
        && (rig->shoulder||hasPouch) && (!Bulk(rig->kind)||BeltFed(rig->kind)||clip==0)) {
        if(rig->ammoBone>=0){next.target=AsM4(pickup);next.showNative=true;next.hideAmmo=false;}
        else AddProp(next,AsM4(pickup));
    }
    if(rig->kind==Kind::Crossbow && clip==1 && entry.manuallySeatedBolt && !VisibleCrossbowRound(o.entity))
        AddProp(next,Mul(Seat(o,*rig,0,0),world),12,true);
    if(rig->ammoBone<0)for(int i=0;i<4;++i)
        if(cycle.staged&(1u<<i))AddProp(next,Mul(Seat(o,*rig,i,cycle.fraction),world));
    AcquireSRWLockExclusive(&lock);
    const bool posed=rig->kind==Kind::Crossbow || next.showNative||next.hideAmmo||next.beltAvailable||next.fraction>0
        || next.mortar.requested;
    if(droppedMortar) mortarDrop={f.source,f.roomEpoch,0};
    else if(mortarDrop.source.sequence && (!next.mortar.planted || !clip || jammed || !controls::MortarControls()
        || mortarDrop.room!=f.roomEpoch || !manual_pistol::Same(o,visual.owner) || !mortarDrop.Current(f.source)))
        mortarDrop={};
    visual=next;presentedBones=posed?o.bones:nullptr;
    mortarAttachment=next.mortarAttachment;mortarRoundAttachment=next.roundAttachment;
    heldMortarRoundAttachment=next.roundSeating?nullptr:next.roundAttachment;
    heldMortarRoundGraphics=heldMortarRoundAttachment.load()?mortarRound.graphics:nullptr;
    if(!next.mortar.requested)mortarPinReported=false;
    ReleaseSRWLockExclusive(&lock);
    if(posed)Pose(o.bones);
    if(result.pumpRear && entry.spentCase) {
        entry.spentCase=false;
        if(originalBulletCase && manualSpasPump.load() && o.weapon==g_curWeapon
            && o.pawn==g_pawn && manual_pistol::Graph(o)) {
            if(auto* strategy=SpasCaseStrategy(o)) {
                originalBulletCase(strategy,nullptr);
                LOG("spas-200: native casing emitted at pump rear");
            }
        }
    }
}
static void AfterFire(uintptr_t weapon,uintptr_t controller,void* pawn,int before) {
    if(!manualSpasPump.load() || pawn!=g_pawn || before<=0 || weapon!=reinterpret_cast<uintptr_t>(g_curWeapon))return;
    Owner o;const Rig* rig=nullptr;
    if(!Inspect(o,rig) || rig->kind!=Kind::Spas || controller!=reinterpret_cast<uintptr_t>(o.controller)
        || *(int*)(o.controller+0x20)!=before-1)return;
    auto& entry=entries[int(Kind::Spas)-1];
    if(!manual_pistol::Same(entry.owner,o)){entry={};entry.owner=o;}
    entry.cycle.AwaitPump();
    entry.spentCase=originalBulletCase && SpasCaseStrategy(o);
    AcquireSRWLockExclusive(&lock);
    if(manual_pistol::Same(visual.owner,o))visual.blocked=true;
    ReleaseSRWLockExclusive(&lock);
}
}
bool SpasPumpAvailable() {
    const auto& rig=fc2vr::special_reload::Rigs[0];
    return manual_pistol::supported
        && special_reload::poses.Find(rig.ammoPose) && special_reload::poses.Find(rig.actionPose);
}
void SetManualSpasPump(bool enabled) {special_reload::manualSpasPump.store(enabled);}
bool SpecialPumpGripReach(const Frame& f) {
    using namespace special_reload;
    if(f.lTrigger>=.15f || !SupportFree(f,false))return false;
    AcquireSRWLockShared(&lock);const auto v=visual;ReleaseSRWLockShared(&lock);
    return v.grip==Grip::Free && Active(v,f,0) && v.rig->kind==Kind::Spas
        && NearAction(v,f.game.Position(Read3(f.lgripO)),std::clamp(f.worldScale,.7f,1.4f));
}
void RequestSpecialNativeReload() {
    using namespace special_reload;
    Owner o;const Rig* rig=nullptr;
    if(!Inspect(o,rig)||WeaponJammed())return;
    if(rig->kind!=Kind::Pkm&&rig->kind!=Kind::M249&&rig->kind!=Kind::Mgl
        &&rig->kind!=Kind::Flare&&rig->kind!=Kind::Flame&&rig->kind!=Kind::Crossbow)return;
    const auto* props=*(uint8_t**)(o.controller+4);
    const int clip=*(int*)(o.controller+0x20);
    if(!manual_pistol::Readable(props,0xA8)||clip<0||clip>=*(const int*)(props+0x8C))return;
    AcquireSRWLockExclusive(&lock);
    if(rig->kind!=Kind::Crossbow && visual.owner.weapon==o.weapon && visual.grip!=Grip::Free) {
        ReleaseSRWLockExclusive(&lock);return;
    }
    nativeButtonOwner=o;nativeButtonUntil=GetTickCount64()+5500;
    ReleaseSRWLockExclusive(&lock);
    LOG("reload-191: rig=%d requested native button reload at clip=%d",int(rig->kind),clip);
}
uint8_t FilterSpecialReloadTrigger(uint8_t trigger) {
    if(UnlimitedLoadedAmmo())return trigger;
    if(!trigger)return trigger;
    AcquireSRWLockShared(&special_reload::lock);
    const auto& view=special_reload::visual;
    const bool blocked=view.rig && (view.rig->kind!=fc2vr::special_reload::Kind::Crossbow || crossbow_reload::Active())
        && view.owner.weapon==g_curWeapon
        && (view.rig->kind==fc2vr::special_reload::Kind::Mortar
            ?view.blocked || !xr::InputCurrent(view.stamp,1)
            :view.blocked && xr::InputCurrent(view.stamp,1));
    ReleaseSRWLockShared(&special_reload::lock);
    return blocked?0:trigger;
}
unsigned ReadSpecialReloadProps(ReloadRoundVisual* out,unsigned capacity) {
    if(!out||!capacity||!WeaponPresentationAllowed())return 0;
    AcquireSRWLockShared(&special_reload::lock);
    const auto& view=special_reload::visual;
    const unsigned count=view.rig && (view.rig->kind!=fc2vr::special_reload::Kind::Crossbow || crossbow_reload::Active())
        && view.owner.weapon==g_curWeapon && xr::InputCurrent(view.stamp,1)
        ?std::min(capacity,view.count):0;
    memcpy(out,view.props,count*sizeof(*out));
    ReleaseSRWLockShared(&special_reload::lock);
    return count;
}
bool MortarPhysicalMode() {
    return !UnlimitedLoadedAmmo() && g_c.manualRifleReload && manual_pistol::supported && special_reload::mortarManualLoad
        && special_reload::mortarPose.shell.weaponKey;
}
bool MortarDropPress(const fc2vr::authority::Stamp& source) {
    using namespace special_reload;
    AcquireSRWLockExclusive(&lock);
    const bool ready=visual.owner.weapon==g_curWeapon && visual.mortar.planted && !visual.blocked
        && xr::InputCurrent(visual.stamp,1);
    const bool press=mortarDrop.Press(source,GetTickCount64(),ready);
    ReleaseSRWLockExclusive(&lock);
    return press;
}
MortarHudAnchor ReadMortarHudAnchor(fc2vr::tracking::Vec3& position,fc2vr::tracking::Vec3& forward,fc2vr::tracking::Vec3& up) {
    // The original pose format animates the shell hand only. Its right glove still follows the controller.
    if(!special_reload::mortarPose.rightGrip.weaponKey || !MortarPlantRequested())return MortarHudAnchor::Controller;
    if(!g_csInit)return MortarHudAnchor::Unavailable;
    Frame frame;Lock();frame=g_frame;Unlock();
    constexpr float worldOrigin[3]{};
    M4 wrist;
    if(!special_reload::PlantedWrist(frame,worldOrigin,wrist))return MortarHudAnchor::Unavailable;
    // In the authored right grip, X points toward the knuckles and Z toward the thumb.
    position=Read3(wrist.m[3]);forward=Read3(wrist.m[0]);up=Read3(wrist.m[2]);
    return MortarHudAnchor::PlantedWrist;
}
bool MortarPlantRequested(fc2vr::tracking::Vec3* viewOrigin,float headOffset,float scale) {
    if(!WeaponPresentationAllowed())return false;
    AcquireSRWLockShared(&special_reload::lock);
    const auto& view=special_reload::visual;
    const auto now=GetTickCount64();
    const bool requested=view.owner.weapon==g_curWeapon && view.mortar.requested
        && now>=view.mortar.lastHeld && now-view.mortar.lastHeld<=300;
    if(requested && viewOrigin)*viewOrigin=fc2vr::mortar::ViewOrigin(view.mortar,headOffset,scale);
    ReleaseSRWLockShared(&special_reload::lock);
    return requested;
}
bool MortarPlantReady() {
    using namespace special_reload;
    if(!WeaponPresentationAllowed())return false;
    AcquireSRWLockShared(&lock);
    const bool ready=visual.owner.weapon==g_curWeapon && visual.mortar.planted
        && xr::InputCurrent(visual.stamp,1);
    ReleaseSRWLockShared(&lock);
    return ready;
}
static bool OwnsMortarSupportGrip(const special_reload::Visual& v,const fc2vr::authority::Stamp& source,
        std::uint64_t press,std::uint64_t now) {
    return press && v.stamp.supportSqueeze==press && v.grip==special_reload::Grip::Ammo && !v.roundSeating && v.mortar.requested
        && controls::MortarControls() && MortarPhysicalMode() && WeaponPresentationAllowed()
        && v.owner.weapon==g_curWeapon && v.owner.pawn==g_pawn && v.owner.gfx==g_wGfx && v.owner.sk==g_wSkel
        && fc2vr::authority::SameContext(v.stamp,source,1)
        && now>=v.supportGripSeenMs && now-v.supportGripSeenMs<=fc2vr::authority::GripGapMs;
}
bool ContinueMortarSupportGrip(const fc2vr::authority::Stamp& previous,std::uint64_t press,std::uint64_t now) {
    using namespace special_reload;
    AcquireSRWLockShared(&lock);
    const bool held=OwnsMortarSupportGrip(visual,previous,press,now);
    ReleaseSRWLockShared(&lock);
    return held;
}
bool QueueMortarAmmoCycle() {
    using namespace special_reload;
    if(!mortarAttachRound || !WeaponPresentationAllowed())return false;
    const auto input=xr::CurrentInputStamp();
    if(!xr::InputCurrent(input,1))return false;
    AcquireSRWLockShared(&lock);
    const bool held=OwnsMortarSupportGrip(visual,input,input.supportSqueeze,GetTickCount64());
    if(held) {
        auto pending=mortarAmmoCycle.load();
        // Two input edges can arrive before the native tick consumes the first.
        while(!mortarAmmoCycle.compare_exchange_weak(pending,pending==input.supportSqueeze?0:input.supportSqueeze)) {}
    }
    ReleaseSRWLockShared(&lock);
    return held;
}
bool MortarAimPoint(fc2vr::tracking::Vec3& point) {
    using namespace special_reload;
    if(!WeaponPresentationAllowed())return false;
    AcquireSRWLockShared(&lock);
    const auto& v=visual;
    const bool ready=v.owner.weapon==g_curWeapon && v.mortar.planted && v.mortarAimHit
        && xr::InputCurrent(v.stamp,1);
    if(ready)point=v.mortarAimPoint;
    ReleaseSRWLockShared(&lock);
    return ready;
}
bool CrossbowReloadInputReady(void* weapon) {
    return weapon && weapon==g_curWeapon && crossbow_reload::Active() && manual_pistol::Mode() && WeaponPresentationAllowed()
        && xr::InputCurrent(xr::CurrentInputStamp(),1);
}
