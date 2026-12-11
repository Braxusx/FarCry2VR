namespace manual_launcher {
using Owner=manual_pistol::Owner;
using namespace fc2vr::launchers;
using Lookup=Handle** (__fastcall*)(void*,void*,Handle**,uint32_t,uint32_t);
using Display=void (__fastcall*)(void*,void*,int,Handle**,void*,int);
using Pawn=void* (__fastcall*)(void*,void*);
static Lookup lookup=nullptr;
static Display display=nullptr;
static Pawn pawnFor=nullptr;
static uintptr_t manager=0, strategyTable=0;
static fc2vr::presentation::NativePistolPoses poses;
static SRWLOCK lock=SRWLOCK_INIT;
struct Lease {
    Owner owner{};
    Rig rig=Rig::None;
    uint8_t* strategy=nullptr;
    Handle* object=nullptr;
    uint8_t* graphics=nullptr;
    bool forcedDisplay=false, originallyVisible=false;
};
static Lease lease;
static RoundHold grip;
static BreechCycle breech;
static fc2vr::tracking::Vec3 bellContact{};
static M79Flick flick;
static float stagedTravel=0;
static std::uint64_t stagedAt=0;
static void* rackWeapon=nullptr;
static uint64_t nextPrepare=0, failedSince=0;
static bool hovering=false;
struct Visual {
    Owner owner{};
    uint8_t* gfx=nullptr;
    fc2vr::authority::Stamp stamp{};
    Rig rig=Rig::None;
    float breechFraction=0.f,stagedTravel=0.f;
    fc2vr::tracking::Vec3 bellContact{};
    fc2vr::body_gear::Pouch pouch{};
    std::uint64_t stagedAt=0;
    bool available=false,held=false,seated=false,doorOpen=false,doorHeld=false,swinging=false,pouchValid=false;
};
static Visual visual;
static struct BreechBones {
    Owner owner;
    Rig rig=Rig::None;
    manual_pistol::Lease::Part parts[3];
} breechBones;
static std::atomic<Bone*> breechPresentationBones{},breechWrittenBones{};
static volatile LONG busy=0;
static void* volatile unavailable=nullptr;

static const char* Name(Rig rig) {
    if(rig==Rig::M79)return "M79";
    return rig==Rig::Gustaf?"Gustaf":"RPG";
}
static bool Init() {
    if(!gameaddr::Verified() || !manual_pistol::supported || !stowed::setVisible)return false;
    const bool gog=gameaddr::Detect()==gameaddr::GOG;
    const auto find=g_base+(gog?0x55670:0x55820), show=g_base+(gog?0x196660:0x198960);
    const auto pawn=g_base+(gog?0x156190:0x156ba0);
    const auto call=g_base+(gog?0x1997a0:0x19ba40);
    const auto slot=g_base+(gog?0xd9fa6c:0xe25e44);
    constexpr uint8_t switchPart[]={0x83,0xec,0x0c,0x8b,0x81,0x84,1,0,0,0x39,0x44,0x24,0x10};
    constexpr uint8_t resolvePawn[]={0x8b,0x41,0x18,0x56,0x8b,0x70,0x0c,0x85,0xf6,0x74,0x25};
    constexpr uint8_t eventPrefix[]={0x83,0xec,0x38,0x53,0x55,0x56,0x33,0xed};
    if(memcmp((void*)show,switchPart,sizeof switchPart)||memcmp((void*)pawn,resolvePawn,sizeof resolvePawn)
        ||memcmp((void*)call,eventPrefix,sizeof eventPrefix)||*(uintptr_t*)slot!=call
        ||memcmp((void*)find,"\x51\x83\x3d",3)||memcmp((void*)(find+7),"\x00\x56\x57\x8b\xf1",5))return false;
    manager=g_base+(gog?0x1594270:0x1644e80);
    lookup=(Lookup)find;display=(Display)show;pawnFor=(Pawn)pawn;strategyTable=slot-0x3C;
    LoadNativeHandPoses("fc2vr_native_rocket_pose.bin",poses);
    LOG("launcher-178: native projectile display verified, authored grip records=%u",unsigned(poses.count));
    return true;
}
static bool Inspect(Owner& o,uint8_t*& strategy,Rig& rig) {
    using manual_pistol::Readable;
    o={};
    if(!lookup || !g_c.manualRifleReload)return false;
    rig=HeldLauncherRig();
    const bool supported=rig==Rig::RPG || (rig==Rig::Gustaf && poses.Find(2) && poses.Find(3))
        || (rig==Rig::M79 && poses.Find(4));
    if(!supported)return false;
    o.weapon=(uint8_t*)g_curWeapon;o.gfx=g_wGfx;o.sk=g_wSkel;o.pawn=g_pawn;
    if(!Readable(o.weapon,0x28) || !Readable(o.sk,0x30))return false;
    o.controller=*(uint8_t**)(o.weapon+0x24);o.bones=*(Bone**)(o.sk+0x20);o.count=*(int*)(o.sk+0x2C);
    o.entity=GadgetEntity(o.gfx);
    if(!o.entity || !manual_pistol::Graph(o))return false;
    strategy=*(uint8_t**)(o.controller+0x54);
    if(!Readable(strategy,0x188) || *(void**)(strategy+0x40)!=o.weapon)return false;
    return *(uintptr_t*)strategy==strategyTable
        && (*(uint32_t*)(strategy+0x178)&*(uint32_t*)(strategy+0x17c))!=0xffffffffu;
}
static bool Current(const Lease& item) {
    using manual_pistol::Readable;
    return native_throw::Entity(item.object) && manual_pistol::Graph(item.owner)
        && Readable(item.strategy,0x188) && *(void**)(item.owner.controller+0x54)==item.strategy
        && *(void**)(item.strategy+0x40)==item.owner.weapon
        && *(uint32_t*)(item.strategy+0x178)==item.object->idLo
        && *(uint32_t*)(item.strategy+0x17c)==item.object->idHi;
}
static bool Mounted(const Lease& item) {
    if(!native_throw::Entity(item.object))return false;
    auto at=*(uint8_t**)(item.object->ent+0x78);
    if(!manual_pistol::Readable(at,0x20))return false;
    auto parent=*(Handle**)(at+0x18);
    return native_throw::Entity(parent)&&parent->ent==item.owner.entity
        && *(int*)(at+0x1C)==(item.rig==Rig::Gustaf?5:3);
}
// The loaded shell is a separate native entity. Hiding only its parent
// leaves it on the wrist until inventory finishes the put-away animation.
static void StowRound(uint8_t* weapon,uint8_t* parent,bool hide) {
    static uint8_t* hiddenOwner=nullptr;
    static uint64_t hiddenId=0;
    using manual_pistol::Readable;
    if(!lookup || (!hide && weapon!=hiddenOwner) || !Readable(weapon,0x28))return;
    if(hide && weapon!=hiddenOwner && (weapon!=g_curWeapon || HeldLauncherRig()!=Rig::Gustaf))return;
    auto* controller=*(uint8_t**)(weapon+0x24);
    if(!Readable(controller,0x58))return;
    auto* strategy=*(uint8_t**)(controller+0x54);
    if(!Readable(strategy,0x188) || *(uintptr_t*)strategy!=strategyTable || *(uint8_t**)(strategy+0x40)!=weapon
        || !*(void**)manager)return;
    Handle* round=nullptr;
    lookup(*(void**)manager,nullptr,&round,*(uint32_t*)(strategy+0x178),*(uint32_t*)(strategy+0x17c));
    auto* entity=native_throw::Entity(round)?round->ent:nullptr;
    auto* at=Readable(entity,0x7c)?*(uint8_t**)(entity+0x78):nullptr;
    auto* mount=Readable(at,0x20)?*(Handle**)(at+0x18):nullptr;
    if(native_throw::Entity(mount) && mount->ent==parent && RoundSocket(Rig::Gustaf,*(int*)(at+0x1c))) {
        const uint64_t id=(uint64_t(round->idHi)<<32)|round->idLo;
        if(hide && (*(uint32_t*)(entity+0x70)&0x100)) {
            stowed::setVisible(entity,nullptr,0);hiddenOwner=weapon;hiddenId=id;
        } else if(!hide && id==hiddenId && *(int*)(controller+0x20)>0 && !(*(uint32_t*)(entity+0x70)&0x100)) {
            stowed::setVisible(entity,nullptr,1);
        }
    }
    if(!hide) {hiddenOwner=nullptr;hiddenId=0;}
    HandleRelease(round);
}
static bool Visible(const Lease& item) {
    return (*(uint32_t*)(item.object->ent+0x70)&0x100)!=0;
}
static M4 BreechModel(const Owner& owner,Rig rig,int bone,float fraction) {
    const auto part=rig==Rig::M79?M79BreechPart(bone,fraction):GustafBreechPart(bone,fraction);
    M4 root;
    if(rig==Rig::Gustaf)root=native_throw::Read(owner.bones[0].model);
    else memcpy(root.m,owner.bones[0].model,64);
    return Mul(native_throw::Read(part.data()),root);
}
static bool BreechReach(const Owner& owner,Rig rig,const Frame& f,float fraction,float* sweep=nullptr,
                        fc2vr::tracking::Vec3* contact=nullptr) {
    if(!manual_pistol::Graph(owner) || !f.leftValid || !f.leftAuthority
        || !std::isfinite(f.worldScale) || f.worldScale<=.01f)return false;
    const bool m79=rig==Rig::M79;
    M4 world;
    if(m79)memcpy(world.m,owner.gfx+0x170,64);
    else world=native_throw::Read(owner.gfx+0x170);
    const auto hand=f.game.Position(Read3(f.lgripO));
    const int movable=m79?M79BarrelBone:GustafBellBone;
    const auto bellWorld=[&](float amount){return Mul(BreechModel(owner,rig,movable,amount),world);};
    const auto bell=bellWorld(fraction);
    if(sweep) {
        const auto center=[&](const M4& m){
            return m79?Add(Read3(m.m[3]),Scale(Read3(m.m[1]),.15f))
                :Subtract(Read3(m.m[3]),Scale(Read3(m.m[0]),.045f));
        };
        const auto closed=center(bellWorld(0)),open=center(bellWorld(1));
        const auto direction=Subtract(open,closed);
        const float length=std::sqrt(DotProduct(direction,direction));
        *sweep=length>.01f?DotProduct(Subtract(hand,closed),direction)/(length*.075f*f.worldScale):NAN;
    }
    if(m79) {
        const auto along=Read3(bell.m[1]);
        const auto delta=Subtract(hand,Read3(bell.m[3]));
        const auto gap=Subtract(delta,Scale(along,std::clamp(DotProduct(delta,along),-.11f,.095f)));
        const auto latch=Mul(BreechModel(owner,rig,M79LatchBone,fraction),world);
        const auto nearLatch=Subtract(hand,Read3(latch.m[3]));
        const float reach=.105f*f.worldScale;
        return DotProduct(gap,gap)<reach*reach || DotProduct(nearLatch,nearLatch)<reach*reach;
    }
    Matrix bellPose;memcpy(bellPose.data(),bell.m,64);
    if(contact) {
        const auto delta=Subtract(hand,Read3(bell.m[3]));
        const float x=DotProduct(delta,Read3(bell.m[0]))+.045f;
        const float z=DotProduct(delta,Read3(bell.m[2]));
        const float radius=std::sqrt(x*x+z*z);
        const float along=std::clamp(DotProduct(delta,Read3(bell.m[1])),-.24f,0.f);
        *contact={-.045f+(radius>.001f?.055f*x/radius:-.055f),along,radius>.001f?.055f*z/radius:0.f};
    }
    if(GustafBellReach(hand,bellPose,f.worldScale))return true;
    const auto latch=Mul(BreechModel(owner,rig,GustafLatchBone,fraction),world);
    Matrix latchPose;memcpy(latchPose.data(),latch.m,64);
    return GustafLatchReach(hand,latchPose,f.worldScale);
}
static void Publish(const Frame* f=nullptr) {
    Visual next;
    if(f) {
        next.owner=lease.owner;next.gfx=lease.graphics;next.stamp=f->source;next.rig=lease.rig;
        next.available=true;next.held=grip.held;
        if(HasBreech(lease.rig)) {
            next.bellContact=bellContact;next.breechFraction=breech.Fraction();next.seated=breech.seated;
            next.doorOpen=breech.open;next.doorHeld=breech.Held();
            next.swinging=breech.Swinging();
            next.stagedTravel=stagedTravel;next.stagedAt=stagedAt;
        }
        if(lease.rig==Rig::M79) {
            bool nearPouch=false;
            next.pouchValid=controls::PistolMagazinePouch(next.pouch,nearPouch);
        }
    }
    AcquireSRWLockExclusive(&lock);
    visual=next;busy=next.held||next.doorHeld;
    breechPresentationBones=next.available && HasBreech(next.rig) && next.breechFraction>0
        ?next.owner.bones:nullptr;
    ReleaseSRWLockExclusive(&lock);
}
static void RestoreBreechLocked() {
    const auto& owner=breechBones.owner;
    const bool m79=breechBones.rig==Rig::M79;
    if(manual_pistol::Graph(owner) && !IsBadWritePtr(owner.bones,owner.count*sizeof(Bone))) {
        for(int i=0;i<(m79?3:2);++i) {
            auto& part=breechBones.parts[i];auto& bone=owner.bones[(m79?M79LatchBone:GustafLatchBone)+i];
            if(!part.moved || bone.locked!=1 || memcmp(bone.model,part.written,64))continue;
            memcpy(bone.model,part.original,64);bone.locked=part.locked;
            owner.sk[0x30]|=3;
        }
    }
    breechBones={};breechWrittenBones=nullptr;
}
static void RestoreBreech(Bone* filter=nullptr) {
    if(filter && filter!=breechWrittenBones.load())return;
    AcquireSRWLockExclusive(&lock);
    if(breechBones.owner.bones && (!filter || filter==breechBones.owner.bones))RestoreBreechLocked();
    ReleaseSRWLockExclusive(&lock);
}
static void PoseBreech(Bone* bones) {
    if(!bones || bones!=breechPresentationBones.load())return;
    AcquireSRWLockExclusive(&lock);
    const auto& v=visual;const auto& owner=v.owner;
    if(v.available && HasBreech(v.rig) && v.breechFraction>0 && owner.weapon==g_curWeapon && bones==owner.bones
        && xr::InputCurrent(v.stamp,1) && manual_pistol::Graph(owner) && !IsBadWritePtr(bones,owner.count*sizeof(Bone))) {
        breechBones.owner=owner;breechBones.rig=v.rig;
        const bool m79=v.rig==Rig::M79;
        for(int i=0;i<(m79?3:2);++i) {
            const auto index=(m79?M79LatchBone:GustafLatchBone)+i;
            auto& part=breechBones.parts[i];auto& bone=bones[index];
            auto posed=BreechModel(owner,v.rig,index,v.breechFraction);
            if(!m79)for(int row=0;row<4;++row)posed.m[row][3]=bone.model[row*4+3];
            memcpy(part.original,bone.model,64);part.locked=bone.locked;part.moved=true;
            memcpy(bone.model,posed.m,64);memcpy(part.written,posed.m,64);bone.locked=1;
        }
        owner.sk[0x30]|=3;
        breechWrittenBones=bones;
    }
    ReleaseSRWLockExclusive(&lock);
}
static void Clear(bool restore) {
    Publish();
    stagedTravel=0;stagedAt=0;
    if(restore)RestoreBreech();
    else {
        AcquireSRWLockExclusive(&lock);
        breechBones={};breechWrittenBones=nullptr;
        ReleaseSRWLockExclusive(&lock);
    }
    if(restore && Current(lease) && Mounted(lease) && *(int*)(lease.owner.controller+0x20)==0
        && *(int*)(lease.strategy+0x184)==2) {
        if(lease.forcedDisplay) {
            void* pawn=pawnFor(lease.owner.weapon,nullptr);
            if(pawn==g_pawn)display(lease.strategy,nullptr,0,&lease.object,pawn,0);
        } else if(!lease.originallyVisible && Visible(lease)) {
            stowed::setVisible(lease.object->ent,nullptr,0);
        }
    }
    HandleRelease(lease.object);lease={};
}
static void ResetRack(bool restore) {
    Clear(restore);grip.Clear();breech={};flick={};rackWeapon=nullptr;hovering=false;
    unavailable=nullptr;nextPrepare=failedSince=0;
}
static bool Prepare(const Owner& owner,uint8_t* strategy,Rig rig) {
    if(!*(void**)manager)return false;
    const auto mode=*(int*)(strategy+0x184);
    if(mode!=0 && mode!=2)return false;
    Lease next;next.owner=owner;next.strategy=strategy;next.rig=rig;
    lookup(*(void**)manager,nullptr,&next.object,*(uint32_t*)(strategy+0x178),*(uint32_t*)(strategy+0x17c));
    if(!Current(next)){HandleRelease(next.object);return false;}
    auto entity=next.object->ent;
    next.graphics=(uint8_t*)GetComp(entity,0x10FDF1AC);
    if(HasBreech(rig) && next.graphics) {
        auto sk=next.graphics+0xE0;
        auto bones=manual_pistol::Readable(sk,0x30)?*(Bone**)(sk+0x20):nullptr;
        const int count=rig==Rig::M79?1:2;
        const uint32_t root=rig==Rig::M79?0x55a51dab:0x1bd78c8b;
        if(!manual_pistol::Readable(bones,count*sizeof(Bone)) || *(int*)(sk+0x2C)!=count
            || bones[0].hash!=root || bones[0].parent!=-1
            || (count==2 && (bones[1].hash!=0xdd4d4e12 || bones[1].parent!=0))) {
            HandleRelease(next.object);return false;
        }
    }
    auto at=*(uint8_t**)(entity+0x78);
    auto parent=manual_pistol::Readable(at,0x20)?*(Handle**)(at+0x18):nullptr;
    // Never take a round already attached to a foreign entity or in flight.
    if(!next.graphics || (native_throw::Entity(parent)&&!Mounted(next))) {HandleRelease(next.object);return false;}
    auto pawn=pawnFor(owner.weapon,nullptr);
    if(pawn!=g_pawn){HandleRelease(next.object);return false;}
    next.originallyVisible=Visible(next);
    if(mode==0){
        display(strategy,nullptr,2,&next.object,pawn,0);
        next.forcedDisplay=true;
    }
    if(!Mounted(next)){
        if(next.forcedDisplay && Current(next))display(strategy,nullptr,0,&next.object,pawn,0);
        HandleRelease(next.object);return false;
    }
    lease=next;return true;
}
static bool NearBack(const Frame& f) {
    return f.headValid && f.leftValid
        && BehindNeck(f.game.Position(Read3(f.lgripO)),BackRoundPose(f,f.leftHanded),f.worldScale,false,f.leftHanded);
}
static bool NearPouch() {
    fc2vr::body_gear::Pouch pose{};bool nearPouch=false;
    return controls::PistolMagazinePouch(pose,nearPouch) && nearPouch;
}
static bool AmmoReach(Rig rig,const Frame& f) {
    return rig==Rig::M79?NearPouch():NearBack(f);
}
static bool PouchAvailable() {
    AcquireSRWLockShared(&lock);const auto v=visual;ReleaseSRWLockShared(&lock);
    return v.available && v.rig==Rig::M79 && v.doorOpen && !v.seated && !v.held
        && v.owner.weapon==g_curWeapon && xr::InputCurrent(v.stamp,1);
}
static bool ClaimsReach(const Frame& f) {
    AcquireSRWLockShared(&lock);const auto v=visual;ReleaseSRWLockShared(&lock);
    return v.available && v.owner.weapon==f.weapon && f.weapon==g_curWeapon
        && !v.swinging && f.leftAuthority && !f.leftSynth
        && fc2vr::authority::Fresh(v.stamp,f.source,GetTickCount64(),0)
        && ((f.lTrigger<.15f && !v.seated && (v.rig==Rig::RPG || v.doorOpen) && AmmoReach(v.rig,f))
            || (HasBreech(v.rig) && (v.doorHeld || ((v.rig==Rig::Gustaf || f.lTrigger<.15f)
                && BreechReach(v.owner,v.rig,f,v.breechFraction)))));
}
static Matrix RoundGrip(Rig rig) {
    if(rig==Rig::M79)return poses.Find(4)->wrist;
    return rig==Rig::Gustaf?poses.Find(2)->wrist:RpgRoundGrip;
}
static bool Presentation(uint8_t* gfx,fc2vr::presentation::ReloadAmmoPresentation& ammo) {
    AcquireSRWLockShared(&lock);const auto v=visual;ReleaseSRWLockShared(&lock);
    if(!v.available || v.seated || gfx!=v.gfx || v.owner.weapon!=g_curWeapon || !xr::InputCurrent(v.stamp,1))return false;
    ammo={};ammo.active=ammo.visible=ammo.launcherBack=true;ammo.held=v.held;ammo.grip=RoundGrip(v.rig);
    if(v.rig==Rig::M79) {
        ammo.magazinePouch=true;
        ammo.visible=v.held || (v.doorOpen && v.pouchValid);
        ammo.pouch=v.pouch;
    }
    return true;
}
static float StagedTravel(uint8_t* gfx) {
    AcquireSRWLockShared(&lock);const auto v=visual;ReleaseSRWLockShared(&lock);
    if(!v.seated || !v.available || v.gfx!=gfx || v.owner.weapon!=g_curWeapon)return 0.f;
    return GustafSeatTravel(v.stagedTravel,v.stagedAt,GetTickCount64());
}
static bool BarrelGrip(const Frame& f,const Visual& v) {
    return v.available && HasBreech(v.rig) && v.doorHeld && v.owner.weapon==f.weapon
        && v.owner.weapon==g_curWeapon && f.lSqueeze>.35f && f.leftAuthority && !f.leftSynth
        && xr::InputCurrent(v.stamp,0) && xr::InputCurrent(f.source,0);
}
static bool BarrelWrist(const Frame& f,const Bone* bones,int count,int wristIndex,const M4& right,const float* localOrigin,M4& left) {
    AcquireSRWLockShared(&lock);const auto v=visual;ReleaseSRWLockShared(&lock);
    const auto* grasp=poses.Find(6);
    if(!BarrelGrip(f,v) || !manual_pistol::Graph(v.owner) || (v.rig==Rig::M79 && !grasp))return false;
    M4 weapon;
    if(g_wfActive)weapon=Mul(g_wfOff,right);
    else {
        weapon=native_throw::Read(v.owner.gfx+0x170);
        for(int i=0;i<3;++i)weapon.m[3][i]-=localOrigin[i];
    }
    if(v.rig==Rig::Gustaf) {
        const auto bell=Mul(BreechModel(v.owner,v.rig,GustafBellBone,v.breechFraction),weapon);
        if(!native_throw::Rigid(bell))return false;
        M4 attachment{};
        attachment.m[0][0]=attachment.m[1][1]=attachment.m[2][2]=attachment.m[3][3]=1;
        Put3(attachment.m[3],v.bellContact);
        const auto contact=Mul(attachment,bell);
        fc2vr::tracking::Vec3 palmOffset{};
        if(!HandPalmOffset(bones,count,wristIndex,palmOffset))return false;
        fc2vr::presentation::Matrix wrist,placed;
        memcpy(wrist.data(),left.m,sizeof(left.m));
        if(!fc2vr::presentation::PlaceSupportPalm(wrist,palmOffset,Read3(contact.m[3]),placed))return false;
        memcpy(left.m,placed.data(),sizeof(left.m));
        return true;
    }
    const auto barrel=Mul(BreechModel(v.owner,v.rig,M79BarrelBone,v.breechFraction),weapon);
    M4 relative;memcpy(relative.m,grasp->wrist.data(),64);
    const auto target=Mul(relative,barrel);
    if(!native_throw::Rigid(target))return false;
    // Keep the latch-side grab near the controller along the length of the
    // barrel. The hand follows the hinge across the other two axes.
    const auto along=Read3(barrel.m[1]);
    const auto hand=f.game.Position(Read3(f.lgripO));
    const auto gap=Subtract(hand,Read3(target.m[3]));
    const float slip=std::clamp(DotProduct(gap,along),-.12f,.10f);
    const auto contact=Add(Read3(target.m[3]),Scale(along,slip));
    const auto correction=Subtract(contact,hand);
    if(DotProduct(correction,correction)>.21f*.21f)return false;
    left=target;Put3(left.m[3],contact);
    return true;
}
static const fc2vr::presentation::NativePistolPose* HandPose(const Frame& f) {
    if(!busy || f.lSqueeze<=.35f || !f.leftAuthority || f.leftSynth)return nullptr;
    AcquireSRWLockShared(&lock);const auto v=visual;ReleaseSRWLockShared(&lock);
    if(v.rig==Rig::M79 && BarrelGrip(f,v))return poses.Find(5);
    if(f.twoHand || v.owner.weapon!=f.weapon || v.owner.weapon!=g_curWeapon
        || !fc2vr::authority::Fresh(v.stamp,f.source,GetTickCount64(),0))return nullptr;
    if(v.doorHeld) {
        // The finger pose is independent of the wrist contact on the moving part.
        const auto* grasp=native_throw::poses.Find(2);
        return grasp?grasp:poses.Find(3);
    }
    if(!v.held)return nullptr;
    return poses.Find(v.rig==Rig::M79?4:v.rig==Rig::Gustaf?2:1);
}
static bool Commit(const Owner& owner,uint8_t* props) {
    if(!Current(lease) || !Mounted(lease) || *(int*)(owner.controller+0x20)!=0
        || *(int*)(owner.controller+0x18)!=0 || manual_pistol::debit(owner.controller+8,nullptr,props+0x88,1)!=1)return false;
    manual_pistol::setClip(owner.weapon,nullptr,1);
    ReplanNativeJam(reinterpret_cast<uintptr_t>(owner.weapon));
    grip.Seated();breech={};Clear(true);
    xr::Haptic(0,.7f,.055f);xr::Haptic(1,.35f,.034f);
    return true;
}
static void Tick(const Frame& f) {
    Owner owner;uint8_t* strategy=nullptr;Rig rig=Rig::None;
    if(!manual_pistol::Mode() || !Inspect(owner,strategy,rig) || owner.weapon!=f.weapon
        || owner.weapon==stowed::hiddenWeapon.load() || controls::WeaponHoldIntent()==int(fc2vr::holsters::Intent::Away)) {
        ResetRack(!controls::LoadingControls());return;
    }
    if(rackWeapon!=owner.weapon){ResetRack(true);rackWeapon=owner.weapon;}
    const auto props=*(uint8_t**)(owner.controller+4);
    const bool haveHeadAndWeapon=f.valid && f.headValid && f.handAuthority && f.headAuthority
        && !f.handSynth && xr::InputCurrent(f.source,1)
        && std::isfinite(f.worldScale) && f.worldScale>.01f;
    const bool freeSupport=haveHeadAndWeapon && f.leftAuthority && !f.leftSynth && xr::InputCurrent(f.source,0)
        && !f.twoHand && !g_climbWas && !g_held[0].active && !g_npc[0].on
        && !controls::PhysicalThrowClaimed(0) && !controls::AmmoPouchAdjusting();
    const bool empty=*(int*)(owner.controller+0x20)==0 && *(int*)(owner.controller+0x18)==0;
    if(!empty || !manual_pistol::Readable(props,0xA8) || manual_pistol::reserve(owner.controller+8,nullptr,props+0x88)<=0) {
        grip.Update(f.source,freeSupport,f.lSqueeze,false,false);
        Clear(true);breech={};flick={};hovering=false;unavailable=nullptr;nextPrepare=failedSince=0;
        return;
    }
    if(lease.object && (!Current(lease) || !Mounted(lease) || *(int*)(strategy+0x184)!=2)) {
        Clear(true);grip.Seated();breech={};flick={};
    }
    const auto now=GetTickCount64();
    if(!lease.object && haveHeadAndWeapon && now>=nextPrepare) {
        if(Prepare(owner,strategy,rig)) {
            LOG("launcher-181: %s rack ready, display=%p",Name(rig),lease.graphics);
            unavailable=nullptr;nextPrepare=failedSince=0;
        } else {
            nextPrepare=now+150;
            if(!failedSince)failedSince=now;
            if(!unavailable && now-failedSince>=1500) {
                unavailable=owner.weapon;
                LOG("launcher-178: launcher rack waiting for native display, fallback enabled (rig=%d mode=%d)",int(rig),*(int*)(strategy+0x184));
            }
        }
    }
    const bool available=lease.object!=nullptr;
    const bool hasBreech=HasBreech(rig);
    const bool inRack=freeSupport && f.lTrigger<.15f && !breech.seated && AmmoReach(rig,f);
    bool doorReach=false, articulated=false;
    if(hasBreech && available && !breech.Ready()) {
        float sweep=NAN;
        const bool wasHeld=breech.Held();
        const bool gustaf=rig==Rig::Gustaf;
        fc2vr::tracking::Vec3 contact{};
        doorReach=!breech.Swinging() && freeSupport && (gustaf || f.lTrigger<.15f)
            && BreechReach(owner,rig,f,breech.Fraction(),&sweep,gustaf && !wasHeld?&contact:nullptr);
        // Reserve an overlapping reach for ammo once the empty breech is open.
        if(inRack && breech.open && !breech.seated && !breech.Held())doorReach=false;
        const bool doorInput=freeSupport && !grip.held;
        articulated=breech.Update(f.source,doorInput,f.lSqueeze,doorReach,sweep,gustaf);
        if(!wasHeld && breech.Held()) {
            bellContact=contact;xr::Haptic(0,.3f,.03f);
        }
        bool flicked=false;
        if(rig==Rig::M79) {
            const bool canFlick=freeSupport && !breech.Swinging() && !breech.Held() && !grip.held
                && !articulated && (!breech.open || breech.seated)
                && f.lSqueeze<.35f && f.lTrigger<.15f && f.rTrigger<.15f;
            if(flick.Update(f.source,canFlick,breech.open,Scale(Read3(f.aimB),-1.f),Read3(f.aimR)))
                breech.StartSwing(now);
            flicked=haveHeadAndWeapon && breech.AdvanceSwing(now);
            articulated=articulated||flicked;
        }
        if(articulated) {
            PlayPistolReloadCue(breech.open?fc2vr::pistol::Cue::Pull:fc2vr::pistol::Cue::Release);
            xr::Haptic(flicked?1:0,.6f,.05f);
            LOG("launcher-182: %s breech %s via %s",Name(rig),
                breech.open?"opened":breech.seated?"closed with round":"closed empty",flicked?"flick":"support grip");
        }
    }
    const bool ammoReach=inRack && (!hasBreech || breech.open) && !breech.Held() && !breech.Swinging()
        && !doorReach && !articulated;
    const bool pickup=grip.Update(f.source,freeSupport&&!breech.Held(),f.lSqueeze,ammoReach,available);
    if(!lease.object){hovering=false;return;}
    // A firing animation can hide the replacement display even after it is
    // attached. Reassert visibility only on the verified empty rack object.
    if(!Visible(lease))stowed::setVisible(lease.object->ent,nullptr,1);
    WorldBodyOcclusion(lease.graphics,lease.graphics+0xE0,"launcher display round");
    Publish(haveHeadAndWeapon?&f:nullptr);
    if(hasBreech && breech.Ready()) {
        if(haveHeadAndWeapon && f.rTrigger<.35f && now-stagedAt>=GustafSeatMs && Commit(owner,props))
            LOG("launcher-181: %s breech closed and round committed",Name(rig));
        return;
    }
    const bool hover=(ammoReach||doorReach) && !grip.held && !breech.Held() && f.lSqueeze<.35f;
    if(hover && !hovering)xr::Haptic(0,.24f,.028f);
    hovering=hover;
    if(pickup){xr::Haptic(0,.55f,.045f);LOG("launcher-178: launcher round picked up rig=%d",int(rig));}
    if(!grip.held || pickup || (hasBreech && !breech.open))return;
    M4 left;
    if(!native_throw::BoneWorld(g_slot[20],left))return;
    fc2vr::presentation::Matrix wrist,socket;
    memcpy(wrist.data(),left.m,64);
    auto installed=native_throw::Read(lease.object->ent+0x30);
    if(rig==Rig::M79) {
        const auto world=native_throw::Read(owner.gfx+0x170);
        installed=Mul(BreechModel(owner,rig,M79RoundBone,1),world);
    }
    memcpy(socket.data(),installed.m,64);
    const auto round=fc2vr::presentation::Multiply(RoundGrip(rig),wrist);
    if(hasBreech) {
        float travel=0;
        const bool atSocket=rig==Rig::M79?AtM79Socket(round,socket,f.worldScale,&travel)
            :AtGustafSocket(round,socket,f.worldScale,&travel);
        if(atSocket && breech.Seat()) {
            stagedTravel=travel;stagedAt=now;
            grip.Seated();Publish(&f);xr::Haptic(0,.7f,.055f);
            PlayPistolReloadCue(fc2vr::pistol::Cue::Insert);
            LOG("launcher-181: %s round staged, travel=%.3f",Name(rig),travel);
        }
    } else if(AtSocket(round,socket,f.worldScale) && Commit(owner,props)) {
        LOG("launcher-178: RPG round seated, reserve decremented once");
    }
}
} // namespace manual_launcher

static bool ResolveLauncherShot(fc2vr::launchers::Rig rig,void* strategy,void* pawn,float* origin,float* direction) {
    using manual_pistol::Readable;
    using namespace fc2vr::launchers;
    if(!pawn || pawn!=g_pawn || !HasBreech(rig))return false;
    manual_pistol::Owner owner;
    owner.weapon=(uint8_t*)g_curWeapon;owner.pawn=(uint8_t*)pawn;owner.gfx=g_wGfx;owner.sk=g_wSkel;
    if(!Readable(owner.weapon,0x28)||!Readable(owner.sk,0x30))return false;
    owner.controller=*(uint8_t**)(owner.weapon+0x24);
    owner.bones=*(Bone**)(owner.sk+0x20);owner.count=*(int*)(owner.sk+0x2C);
    owner.entity=GadgetEntity(owner.gfx);
    if(!owner.entity || owner.count!=7 || !manual_pistol::Graph(owner)
        || *(void**)(owner.controller+0x54)!=strategy
        || Model(owner.bones,owner.count)!=rig)return false;
    if(!origin || !direction)return true; // tracked Gustaf ray already carries its muzzle and bore
    const auto world=native_throw::Read(owner.gfx+0x170);
    const auto modelWorld=[&](int bone) {
        const auto posed=Mul(native_throw::Read(owner.bones[bone].model),world);
        fc2vr::presentation::Matrix model;memcpy(model.data(),posed.m,64);return model;
    };
    fc2vr::tracking::Vec3 exit,axis;
    const bool valid=rig==Rig::Gustaf?GustafBore(modelWorld(GustafTubeBone),exit,axis)
        :M79Bore(modelWorld(M79BarrelBone),modelWorld(M79MuzzleBone),exit,axis);
    if(!valid)return false;
    Put3(origin,exit);Put3(direction,axis);
    return true;
}

static bool LauncherOwnsReload(void* controller) {
    if(special_reload::Owns(controller))return true;
    manual_pistol::Owner owner;uint8_t* strategy=nullptr;fc2vr::launchers::Rig rig=fc2vr::launchers::Rig::None;
    return manual_pistol::Mode() && manual_launcher::Inspect(owner,strategy,rig)
        && manual_launcher::unavailable!=owner.weapon
        && (!controller || owner.controller==controller);
}
static void LauncherReloadTick(const Frame& f) {
    manual_launcher::Tick(f);
    special_reload::Tick(f);
}
bool ManualLauncherReloadInput() {return LauncherOwnsReload(nullptr)&&!WeaponJammed();}
