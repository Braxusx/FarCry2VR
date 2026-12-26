// Gameplay-thread native ammo transactions and confirmed pump completion.
namespace manual_shotgun {
using Owner=manual_pistol::Owner;
using fc2vr::shotgun::Shell;
static SRWLOCK lock=SRWLOCK_INIT;
static volatile LONG active=0,busy=0,blocked=0,pouchAvailable=0;
struct Entry {Owner owner{};fc2vr::shotgun::State state{};uint64_t emptyInsertUntil=0;};
static Entry entries[8];static int current=-1;
struct Visual {Owner owner{};M4 target{};uint64_t time=0;bool show=false,held=false;fc2vr::body_gear::Pouch pouch{};};
static Visual visual;
struct Lease {Owner owner{};float before[16]{},written[16]{};uint8_t locked=0;bool valid=false;};
static Lease lease;
static bool InspectRig(Owner& o) {
    if(!o.weapon || !o.sk || !o.gfx || !o.pawn)return false;
    if(!manual_pistol::Readable(o.weapon,0x28)||!manual_pistol::Readable(o.sk+0x20,16))return false;
    o.controller=*(uint8_t**)(o.weapon+0x24);o.bones=*(Bone**)(o.sk+0x20);o.count=*(int*)(o.sk+0x2C);
    if(o.count!=fc2vr::weapons::IthacaBoneCount||!manual_pistol::Readable(o.bones,o.count*sizeof(Bone))
        ||!fc2vr::weapons::IsIthacaRig(o.bones,o.count))return false;
    auto handle=*(uint8_t**)(o.weapon+8);if(!manual_pistol::Readable(handle,16))return false;
    o.entity=*(uint8_t**)(handle+12);o.mag=1; // Verified native BULLET mesh, not the CLIP loading flap.
    return manual_pistol::Graph(o);
}
static bool Inspect(Owner& o) {
    o={};
    if(UnlimitedLoadedAmmo() || !manual_pistol::supported || !g_c.manualShotgunReload || !g_pumpSupported)return false;
    o.weapon=(uint8_t*)g_curWeapon;o.gfx=g_wGfx;o.sk=g_wSkel;o.pawn=g_pawn;
    return InspectRig(o);
}
static bool Mode(){return !UnlimitedLoadedAmmo() && controls::NormalControls()&&!controls::LoadingControls()&&!controls::MapOpen()
    &&!controls::PhoneOut()&&!controls::VehicleMode()&&!controls::PassiveRide();}
static bool EmptyInsertionCasing(void* pawn) {
    Owner o;
    if(pawn!=g_pawn || !Mode() || !manual_shotgun::Inspect(o)) return false;
    const auto now=GetTickCount64();
    AcquireSRWLockShared(&lock);
    const bool suppress=current>=0 && manual_pistol::Same(entries[current].owner,o)
        && now<entries[current].emptyInsertUntil;
    ReleaseSRWLockShared(&lock);
    return suppress;
}
static void Restore(Bone* filter=nullptr) {
    AcquireSRWLockExclusive(&lock);
    if(lease.valid&&(!filter||filter==lease.owner.bones)) {
        const auto& o=lease.owner;
        if(manual_pistol::Graph(o)&&!IsBadWritePtr(o.bones,o.count*sizeof(Bone))) {
            auto& b=o.bones[1];
            if(b.locked==1&&!memcmp(b.model,lease.written,64)) {memcpy(b.model,lease.before,64);b.locked=lease.locked;o.sk[0x30]|=3;}
        }
        lease={};
    }
    ReleaseSRWLockExclusive(&lock);
}
static void Pose(Bone* bones) {
    AcquireSRWLockExclusive(&lock);const auto v=visual;const auto& o=v.owner;
    if(v.time&&GetTickCount64()-v.time<150&&o.weapon==g_curWeapon&&bones==o.bones
        &&manual_pistol::Graph(o)&&!IsBadWritePtr(bones,o.count*sizeof(Bone))) {
        M4 world,inverse;memcpy(world.m,o.gfx+0x170,64);
        if(Inv(world,inverse)) {
            lease.owner=o;lease.valid=true;memcpy(lease.before,bones[1].model,64);lease.locked=bones[1].locked;
            auto placed=Mul(v.target,inverse);
            if(!v.show)for(int row=0;row<3;++row)for(int col=0;col<3;++col)placed.m[row][col]=0;
            memcpy(bones[1].model,placed.m,64);memcpy(lease.written,placed.m,64);bones[1].locked=1;o.sk[0x30]|=3;
        }
    }
    ReleaseSRWLockExclusive(&lock);
}
static bool Closed(const Owner& o) {
    bool closed=true;AcquireSRWLockShared(&g_pumpLock);
    for(const auto& p:g_pumpOwners)if(p.owner.weapon==(uintptr_t)o.weapon&&p.owner.bones==(uintptr_t)o.bones)
        closed=p.output.fraction*fc2vr::weapons::kPumpTravel<=fc2vr::weapons::kPumpFront;
    ReleaseSRWLockShared(&g_pumpLock);return closed;
}
static M4 ShellGrip() {
    // The record stores the native BULLET-in-left-wrist transform together
    // with that same reload frame's fifteen left finger transforms.
    if(const auto* pose=NativeShellPose()){M4 m;memcpy(m.m,pose->wrist.data(),64);return m;}
    // Native shell +Y follows the thumb side of the accepted posed left wrist.
    // Its 18 mm centre offset seats the 60 mm body in the closed palm.
    M4 m{};m.m[0][0]=1;m.m[1][2]=-1;m.m[2][1]=1;m.m[3][3]=1;
    m.m[3][0]=.065f;m.m[3][1]=.025f;m.m[3][2]=.020f;return m;
}
static bool PresentationPart(uint8_t* gfx,int bone,fc2vr::presentation::ReloadAmmoPresentation& out) {
    AcquireSRWLockShared(&lock);
    const auto& v=visual;const auto now=GetTickCount64();
    const bool found=v.time&&now>=v.time&&now-v.time<150&&bone>=0&&bone==v.owner.mag
        &&gfx==v.owner.gfx&&v.owner.weapon==g_curWeapon&&manual_pistol::Graph(v.owner);
    if(found) {
        out={};out.active=true;out.held=v.held;out.visible=v.show;const auto grip=ShellGrip();memcpy(out.grip.data(),grip.m,64);
        out.pouch=v.pouch;
    }
    ReleaseSRWLockShared(&lock);return found;
}
static void Tick(const Frame& f) {
    Restore();Owner o;const uint64_t now=GetTickCount64();
    const bool owned=manual_shotgun::Inspect(o)&&Mode()&&WeaponPresentationAllowed()&&f.weapon==o.weapon;
    MaintainShotgunReloadAudio(owned?o.weapon:nullptr,now);
    if(!owned) {
        AcquireSRWLockExclusive(&lock);
        for(auto& e:entries){e.state.CancelGesture();e.emptyInsertUntil=0;}
        visual={};current=-1;
        if(controls::LoadingControls()||UnlimitedLoadedAmmo()||!g_c.manualShotgunReload)for(auto& e:entries)e={};
        ReleaseSRWLockExclusive(&lock);active=busy=blocked=pouchAvailable=0;return;
    }
    int clip=*(int*)(o.controller+0x20);const int jam=*(int*)(o.controller+0x18);
    auto props=*(uint8_t**)(o.controller+4);
    if(!fc2vr::shotgun::ValidClip(clip)||!manual_pistol::Readable(props,0xA8)) {active=busy=pouchAvailable=0;blocked=1;return;}
    const bool tracked=f.valid&&f.handValid&&f.leftValid&&f.handAuthority&&f.leftAuthority&&!f.handSynth&&!f.leftSynth
        &&xr::InputCurrent(f.source,0)&&xr::InputCurrent(f.source,1)&&std::isfinite(f.worldScale)&&f.worldScale>.01f;
    int index=-1;
    AcquireSRWLockExclusive(&lock);
    for(int i=0;i<8;++i)if(manual_pistol::Same(entries[i].owner,o)){index=i;break;}
    if(index<0)for(int i=0;i<8;++i)if(!entries[i].owner.weapon||!manual_pistol::Graph(entries[i].owner)){index=i;break;}
    if(index<0){ReleaseSRWLockExclusive(&lock);active=busy=pouchAvailable=0;blocked=1;return;}
    auto& entry=entries[index];if(!manual_pistol::Same(entry.owner,o)){entry={};entry.owner=o;entry.state.Init(clip);}
    const bool manualPump=ReadManualPump();
    if(!manualPump)entry.state.AutomaticCycle(clip);
    current=index;
    const bool needsPump=entry.state.NeedsChamber(clip);
    ReleaseSRWLockExclusive(&lock);
    if(manualPump && UpdateShotgunChamber((uintptr_t)o.weapon,(uintptr_t)o.bones,needsPump)) {
        AcquireSRWLockExclusive(&lock);entry.state.PumpCompleted(clip);ReleaseSRWLockExclusive(&lock);
    }
    const int available=manual_pistol::reserve(o.controller+8,nullptr,props+0x88);
    const int missing=manual_pistol::missing(o.controller,nullptr);
    fc2vr::body_gear::Pouch pouch{};bool nearPouch=false;const bool pouchValid=controls::PistolMagazinePouch(pouch,nearPouch);
    M4 root,world,inverse;memcpy(root.m,o.bones[0].model,64);memcpy(world.m,o.gfx+0x170,64);
    const auto gun=Mul(root,world);bool nearPort=false;
    if(Inv(gun,inverse)) {
        const auto palm=f.game.Position(Read3(f.lgripO));float raw[3],local[3];Put3(raw,palm);XformPt(inverse,raw,local);
        // Bottom loading opening around the native CLIP carrier, never the top/barrel.
        nearPort=std::fabs(local[0]+.0017f)<.075f&&std::fabs(local[1]-.194f)<.075f
            &&local[2]<.035f&&local[2]>-.105f;
    }
    fc2vr::shotgun::Input in;in.allowed=jam==0&&!f.twoHand&&!g_climbWas&&!controls::PhysicalThrowClaimed(0)
        &&!controls::AmmoPouchAdjusting()&&!g_held[0].active&&!g_npc[0].on;
    in.tracked=tracked;in.pouch=pouchValid&&nearPouch&&f.lTrigger<.15f;in.port=nearPort;in.actionClosed=Closed(o);
    in.clip=clip;in.reserve=available;in.missing=missing;in.sequence=f.source.sequence;
    in.generation=f.source.generation;in.leftGeneration=f.source.handGeneration[0];in.rightGeneration=f.source.handGeneration[1];
    AcquireSRWLockExclusive(&lock);in.grip=f.lSqueeze>(entry.state.down?.35f:.6f);const auto result=entry.state.Step(in);ReleaseSRWLockExclusive(&lock);
    int after=clip;bool inserted=false;
    if(result.insert&&manual_pistol::Graph(o)) {
        // Recheck native totals/capacity immediately before the one-shell transfer.
        const int actual=*(int*)(o.controller+0x20);
        inserted=fc2vr::shotgun::InsertAmmo(actual,manual_pistol::missing(o.controller,nullptr),
            manual_pistol::reserve(o.controller+8,nullptr,props+0x88),
            [&](int n){return manual_pistol::debit(o.controller+8,nullptr,props+0x88,n);},
            [&](int n){
                if(actual==0) {
                    AcquireSRWLockExclusive(&lock);
                    // The native animation graph can react to leaving empty.
                    // Its casing event must not eject from an empty chamber.
                    if(entry.state.chamber==fc2vr::shotgun::Chamber::Empty)
                        entry.emptyInsertUntil=now+350;
                    ReleaseSRWLockExclusive(&lock);
                }
                manual_pistol::setClip(o.weapon,nullptr,n);
            },after);
        // Native per-shell reload cycles also roll the next potential jam.
        if(inserted&&!ReplanNativeJam(reinterpret_cast<uintptr_t>(o.weapon)))LOG("reload-164: shotgun jam planning unavailable");
    }
    const int visibleReserve=inserted?manual_pistol::reserve(o.controller+8,nullptr,props+0x88):available;
    AcquireSRWLockExclusive(&lock);if(inserted)entry.state.Inserted(after);
    if(!manualPump)entry.state.AutomaticCycle(after);
    const auto state=entry.state;active=1;busy=state.shell==Shell::Hand;blocked=!state.CanFire(after);
    pouchAvailable=tracked&&jam==0&&visibleReserve>0&&state.shell==Shell::Pouch;visual={};
    if(tracked&&pouchValid) {
        visual.owner=o;visual.time=now;visual.show=busy||visibleReserve>0;
        visual.held=busy!=0;visual.pouch=pouch;
        visual.target.m[0][0]=visual.target.m[1][1]=visual.target.m[2][2]=visual.target.m[3][3]=1;
        if(busy) {M4 wrist;if(native_throw::BoneWorld(g_slot[20],wrist))visual.target=Mul(ShellGrip(),wrist);else visual.show=false;}
        else {
            // Upright shell in the pouch; native +Y is the shell's long axis.
            const auto target=pouch.world;memcpy(visual.target.m,target.data(),64);
        }
    }
    ReleaseSRWLockExclusive(&lock);
    if(inserted){PlayShotgunInsertCue(o.weapon);xr::Haptic(0,.65f,.045f);xr::Haptic(1,.25f,.025f);}
    if(result.pickup)xr::Haptic(0,.4f,.035f);
    if(result.pickup||inserted)LOG("shotgun-160: pickup=%d insert=%d clip=%d reserve=%d chamber=%d",result.pickup,inserted,after,available,int(state.chamber));
}
static bool ColdControllerOwns(void* controller,Owner o) {
    using manual_pistol::Readable;
    // Eligibility and the animation's shell transfer can both arrive before
    // the first hand frame. Check their actual receiver against local inventory.
    if(!g_c.manualShotgunReload || !manual_pistol::supported || !g_pumpSupported || !Readable(controller,4) || !g_pawn || !WeaponPresentationAllowed())return false;
    auto* weapon=*static_cast<uint8_t**>(controller);
    if(!Readable(weapon,0x28) || *(void**)(weapon+0x24)!=controller)return false;
    auto* handle=*(uint8_t**)(weapon+8);
    if(!Readable(handle,16))return false;
    auto* entity=*(uint8_t**)(handle+12);
    // A current, linked graphic has already been classified above.
    if(weapon==o.weapon && o.count>0 && o.bones && Readable(o.gfx,16) && o.sk==o.gfx+0xe0) {
        auto* graphicHandle=*(uint8_t**)(o.gfx+8);
        if(Readable(graphicHandle,16) && entity && *(uint8_t**)(graphicHandle+12)==entity)return false;
    }
    o={};o.pawn=g_pawn;o.weapon=weapon;
    o.gfx=PrimaryReloadGraphics(o.pawn,weapon,entity);
    if(!Readable(o.gfx,0x1b0))return false;
    o.sk=o.gfx+0xe0;
    return InspectRig(o) && o.controller==controller;
}
static bool BeforeFire(void* strategy,void* pawn) {
    if(!pawn || pawn!=g_pawn || !manual_shotgun::Mode() || !manual_pistol::Readable(strategy,0x54))return true;
    auto* weapon=*(uint8_t**)((uint8_t*)strategy+0x40);
    Owner o;
    if(!manual_shotgun::Inspect(o) || weapon!=o.weapon) {
        // A local manual gun must establish its chamber before its first shot.
        // Other strategies keep their ordinary fire path.
        if(!g_c.manualShotgunReload || !manual_pistol::Readable(weapon,0x28))return true;
        auto* controller=*(uint8_t**)(weapon+0x24);
        return !controller || !ColdControllerOwns(controller,o);
    }
    AcquireSRWLockShared(&lock);
    const bool allow=current>=0&&manual_pistol::Same(entries[current].owner,o)&&entries[current].state.CanFire(*(int*)(o.controller+0x20));
    ReleaseSRWLockShared(&lock);return allow;
}
static void AfterFire(void* strategy,void* pawn,int before) {
    Owner o;if(pawn!=g_pawn||!manual_shotgun::Inspect(o)||!manual_pistol::Readable(strategy,0x54)||*(uint8_t**)((uint8_t*)strategy+0x40)!=o.weapon)return;
    const int after=*(int*)(o.controller+0x20);if(before<=0||after!=before-1)return;
    AcquireSRWLockExclusive(&lock);
    if(current>=0&&manual_pistol::Same(entries[current].owner,o)){
        entries[current].emptyInsertUntil=0;
        auto& state=entries[current].state;
        if(ReadManualPump())state.Shot(after);
        else state.AutomaticCycle(after);
        blocked=!state.CanFire(after);
    }
    ReleaseSRWLockExclusive(&lock);
}
}
bool ManualShotgunReloadActive(){return manual_shotgun::active!=0;}
bool ManualShotgunReloadInput(){return ShotgunOwnsReload(nullptr)&&!WeaponJammed();}
bool ManualShotgunLeftBusy(){return manual_shotgun::busy!=0;}
uint8_t FilterManualShotgunTrigger(uint8_t trigger){
    if(!trigger||!manual_shotgun::active||!manual_shotgun::blocked)return trigger;
    manual_shotgun::Owner owner;
    if(!manual_shotgun::Mode()||!manual_shotgun::Inspect(owner))return trigger;
    AcquireSRWLockShared(&manual_shotgun::lock);
    const int index=manual_shotgun::current;
    const bool blocked=index>=0&&manual_pistol::Same(manual_shotgun::entries[index].owner,owner)
        &&manual_shotgun::blocked;
    ReleaseSRWLockShared(&manual_shotgun::lock);
    return blocked?0:trigger;
}
bool ManualAmmoHandBusy(bool retainForegrip){return ManualPistolGrasp()||ManualShotgunLeftBusy()||manual_launcher::busy||special_reload::Busy(retainForegrip);}
bool ManualAmmoPouchAvailable(){
    if(manual_shotgun::pouchAvailable || manual_launcher::PouchAvailable() || special_reload::PouchAvailable())return true;
    AcquireSRWLockShared(&manual_pistol::lock);
    const bool available=manual_pistol::active&&manual_pistol::current>=0
        &&manual_pistol::entries[manual_pistol::current].state.magazine==fc2vr::pistol::Magazine::Pouch;
    ReleaseSRWLockShared(&manual_pistol::lock);return available;
}
static bool ShotgunOwnsReload(void* controller) {
    if(!manual_shotgun::Mode() || !manual_pistol::supported || !g_c.manualShotgunReload || !g_pumpSupported)return false;
    manual_shotgun::Owner o;
    if(manual_shotgun::Inspect(o) && (!controller || o.controller==controller))return true;
    return manual_shotgun::ColdControllerOwns(controller,o);
}
static void ShotgunReloadTick(const Frame& f){manual_shotgun::Tick(f);}
