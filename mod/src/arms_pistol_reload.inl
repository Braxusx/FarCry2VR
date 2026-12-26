// Game-thread magazine ownership; animation jobs consume only a copied visual.
namespace manual_pistol {
using fc2vr::pistol::Magazine;
static SRWLOCK lock=SRWLOCK_INIT;
static volatile LONG supported=0,active=0,busy=0,grasp=0,blocked=0,ejectRequest=0;
static void* volatile ejectOwner=nullptr;
struct Owner {
    uint8_t *weapon=nullptr,*controller=nullptr,*gfx=nullptr,*sk=nullptr,*entity=nullptr,*pawn=nullptr;
    Bone* bones=nullptr;
    int count=0,mag=-1,charging=-1,linked=-1;
    RifleReloadParts rifle;
    uint32_t key=0;
};
struct Entry {
    Owner owner;fc2vr::pistol::State state;M4 ejected{};uint64_t ejectTime=0;
    uint64_t chargingSince=0;
    fc2vr::weapons::CasingCycle casing;
    uint64_t casingCycle=0;
};
static Entry entries[16];static int current=-1;
struct Visual {
    Owner owner;
    Magazine magazine=Magazine::Installed;
    M4 target{},chargingFromRight{},chargeWorld{},chargeGun{};
    fc2vr::presentation::Matrix magazineGrip{};
    fc2vr::presentation::NativePistolPose blendedMagazine;
    float pull=0,boltTurn=0;
    float magazineBlend=1;
    fc2vr::body_gear::Pouch pouch{};
    uint64_t time=0,generation=0,leftGeneration=0,rightGeneration=0,chargingSince=0;
    bool charging=false,wristLocked=false,canCharge=false,settledPouch=false,chargingTrigger=false;
};
static Visual visual;
static fc2vr::presentation::NativePistolPoses magazinePoses,magazinePickupPoses,chargingPoses;
static bool haveChargingAnchors=false;
static fc2vr::presentation::Matrix MagazineOffset(uint32_t key) {
    const auto* pose=magazinePoses.Find(key);
    return pose?pose->wrist:fc2vr::pistol::MagazineGrip();
}
struct Lease {
    Owner owner;
    struct Part {float original[16]{},written[16]{};uint8_t locked=0;bool moved=false;};
    Part mag,charging,linked;
    bool valid=false;
};
static Lease lease;
using Query=int (__fastcall*)(void*,void*);
using Reserve=int (__fastcall*)(void*,void*,const void*);
using Debit=int (__fastcall*)(void*,void*,const void*,int);
using SetClip=void (__fastcall*)(void*,void*,int);
using CanReload=bool (__fastcall*)(void*,void*);
using ReloadCycle=void (__fastcall*)(void*,void*,void*);
static Query missing=nullptr;static Reserve reserve=nullptr;static Debit debit=nullptr;static SetClip setClip=nullptr;static CanReload originalCanReload=nullptr;
static ReloadCycle originalReloadCycle=nullptr;
static bool Readable(const void* p,size_t n){return p && !IsBadReadPtr(p,n);}
static bool Graph(const Owner& o) {
    if(!o.pawn || o.pawn!=g_pawn || !Readable(o.weapon,0x28) || *(uint8_t**)(o.weapon+0x24)!=o.controller || !Readable(o.controller,0x6C)
        || *(uint8_t**)o.controller!=o.weapon || !Readable(o.gfx,0x1B0) || o.sk!=o.gfx+0xE0
        || *(Bone**)(o.sk+0x20)!=o.bones || *(int*)(o.sk+0x2C)!=o.count || !Readable(o.bones,o.count*sizeof(Bone)))return false;
    auto wh=*(uint8_t**)(o.weapon+8),gh=*(uint8_t**)(o.gfx+8);
    return Readable(wh,16)&&Readable(gh,16)&&*(uint8_t**)(wh+12)==o.entity&&*(uint8_t**)(gh+12)==o.entity;
}
static bool Inspect(Owner& o) {
    o={};if(UnlimitedLoadedAmmo() || !supported || (!g_c.manualPistolReload&&!g_c.manualRifleReload) || !g_pawn || !g_curWeapon || !g_wSkel || !g_wGfx)return false;
    o.weapon=(uint8_t*)g_curWeapon;o.gfx=g_wGfx;o.sk=g_wSkel;o.pawn=g_pawn;
    if(!Readable(o.weapon,0x28)||!Readable(o.sk+0x20,16))return false;
    o.controller=*(uint8_t**)(o.weapon+0x24);o.bones=*(Bone**)(o.sk+0x20);o.count=*(int*)(o.sk+0x2C);
    if(o.count<8||o.count>11||!Readable(o.bones,o.count*sizeof(Bone)))return false;
    if(g_c.manualRifleReload)o.rifle=RifleReloadRig(o.bones,o.count);
    o.key=o.rifle.key;
    if(!o.key&&g_c.manualPistolReload)o.key=PistolRigKey(o.bones,o.count);
    if(!o.key)return false;
    if(o.key==Mp5Key && (!haveChargingAnchors || !chargingPoses.Find(o.key) || !magazinePoses.Find(o.key)))return false;
    auto wh=*(uint8_t**)(o.weapon+8);if(!Readable(wh,16))return false;o.entity=*(uint8_t**)(wh+12);
    const uint32_t charging=o.rifle.key?o.rifle.handle:0x85bb2cd2;
    for(int i=0;i<o.count;++i) {
        if(o.bones[i].hash==0x9bb5f9d3)o.mag=i;
        if(o.bones[i].hash==charging)o.charging=i;
        if(o.rifle.linked && o.bones[i].hash==o.rifle.linked)o.linked=i;
    }
    return o.mag>=0&&o.charging>=0&&(!o.rifle.linked||o.linked>=0)&&Graph(o);
}
static bool Same(const Owner& a,const Owner& b){return a.weapon==b.weapon&&a.controller==b.controller&&a.pawn==b.pawn&&a.bones==b.bones&&a.entity==b.entity;}
static M4 PartAt(const Owner& owner,const float* rest,float distance) {
    M4 part;memcpy(part.m,rest,64);
    for(int i=0;i<3;++i)part.m[3][i]-=owner.bones[0].model[4+i]*distance;
    return part;
}
static M4 M1903BoltModel(const Owner& o,float travel,float turn) {
    // SLIDE bind position and open angle from the shipped M1903 rig.
    const float angle=.91f*turn,c=std::cos(angle),s=std::sin(angle);
    const M4 bolt{{{c,0,-s,0},{0,1,0,0},{s,0,c,0},{-.006832f,.085129f-travel,.078119f,1}}};
    M4 root;memcpy(root.m,o.bones[0].model,64);
    return Mul(bolt,root);
}
static bool NativeWristOffset(const Owner& o,M4& result) {
    if(!Readable(o.entity+0x78,4)||!Readable(o.pawn+8,4))return false;
    auto node=*(uint8_t**)(o.entity+0x78);
    if(!Readable(node,0xC0)||g_slot[12]<0||*(int*)(node+0x1C)!=g_slot[12])return false;
    auto parent=*(uint8_t**)(node+0x18),player=*(uint8_t**)(o.pawn+8);
    if(!Readable(parent,16)||!Readable(player,16)||!*(uint8_t**)(player+12)
        ||*(uint8_t**)(parent+12)!=*(uint8_t**)(player+12))return false;
    using namespace fc2vr::presentation;
    Matrix mat;memcpy(mat.data(),node+0x80,64);mat[3]=mat[7]=mat[11]=0;mat[15]=1;
    if(!detail::Rigid(mat)||PoseDistance(mat,Identity())>.3f)return false;
    memcpy(result.m,mat.data(),64);return true;
}
static bool Mode() {
    return !UnlimitedLoadedAmmo() && controls::NormalControls()&&!controls::LoadingControls()&&!controls::MapOpen()
        &&!controls::PhoneOut()&&!controls::VehicleMode()&&!controls::PassiveRide();
}
// Vehicle graphs also run during a draw/holster blend. Keep automatic clip
// writes gated by the native local seat and weapon, independently of XR freshness.
static bool DriverMode() {
    return !UnlimitedLoadedAmmo() && g_c.manualPistolReload && DriverSidearmAnimating(controls::DriverSidearmSeat());
}
static bool CurrentOwner(Owner& o) {
    if(Mode()) return Inspect(o);
    return DriverMode() && Inspect(o) && !o.rifle.key && DriverHasSecondary(o.pawn,reinterpret_cast<uintptr_t>(o.weapon));
}
static bool OwnsReload(void* self) {
    auto* weapon=static_cast<uint8_t*>(g_curWeapon);
    if(self && no_jam::Unlimited() && weapon && Readable(weapon,0x28)
        && *reinterpret_cast<void**>(weapon+0x24)==self)return true;
    Owner o;
    return ShotgunOwnsReload(self)||LauncherOwnsReload(self)||(CurrentOwner(o)&&self==o.controller);
}
static bool __fastcall HookCanReload(void* self,void* edx) {
    if(OwnsReload(self))return false;
    return originalCanReload(self,edx);
}
static int __cdecl SkipJamAnimation(void* self) {
    const bool skip=OwnsReload(self);
    if(skip)LOG("reload-161: manual owner=%p skips native jam-end reload animation",self);
    return skip?1:0;
}
static void __fastcall HookReloadCycle(void* self,void* edx,void* actor) {
    // Native animation callbacks bypass CanReload. Reject the complete cycle
    // before it requests another loop AND before its reserve debit/clip write.
    if(OwnsReload(self)){LOG("reload-161: manual owner=%p rejects native reload cycle",self);return;}
    originalReloadCycle(self,edx,actor);
}
static void Restore(Bone* filter=nullptr) {
    AcquireSRWLockExclusive(&lock);
    if(lease.valid&&(!filter||filter==lease.owner.bones)) {
        const auto& o=lease.owner;
        if(Graph(o)&&!IsBadWritePtr(o.bones,o.count*sizeof(Bone))) {
            auto restore=[&](int index,const Lease::Part& part) {
                if(!part.moved)return;
                auto& bone=o.bones[index];
                if(bone.locked!=1||memcmp(bone.model,part.written,64))return;
                memcpy(bone.model,part.original,64);bone.locked=part.locked;o.sk[0x30]|=3;
            };
            restore(o.mag,lease.mag);
            restore(o.charging,lease.charging);
            restore(o.linked,lease.linked);
        }
        lease={};
    }
    ReleaseSRWLockExclusive(&lock);
}
static void Pose(Bone* bones) {
    AcquireSRWLockExclusive(&lock);
    const auto v=visual;const auto& o=v.owner;
    if(v.time && GetTickCount64()-v.time<150 && bones==o.bones && Graph(o) && o.weapon==g_curWeapon
        && (v.magazine!=Magazine::Installed || v.pull>0 || o.key==M1903Key) && !IsBadWritePtr(bones,o.count*sizeof(Bone))) {
        lease={};lease.owner=o;lease.valid=true;
        auto writePart=[&](int index,Lease::Part& part,const float* transform) {
            auto& bone=bones[index];
            memcpy(part.original,bone.model,64);part.locked=bone.locked;
            memcpy(bone.model,transform,64);bone.locked=1;
            memcpy(part.written,transform,64);part.moved=true;
        };
        if(v.magazine!=Magazine::Installed) {
            M4 world,inverse;memcpy(world.m,o.gfx+0x170,64);
            if(Inv(world,inverse)) {
                const auto placed=Mul(v.target,inverse);
                writePart(o.mag,lease.mag,&placed.m[0][0]);
            }
        }
        if(o.key==M1903Key) {
            const auto transform=M1903BoltModel(o,v.pull,v.boltTurn);
            writePart(o.charging,lease.charging,&transform.m[0][0]);
        } else if(v.pull>0) {
            auto movePart=[&](int index,Lease::Part& part,float distance) {
                const auto transform=PartAt(o,bones[index].model,distance);
                writePart(index,part,&transform.m[0][0]);
            };
            const float distance=std::min(v.pull,o.rifle.stroke);
            movePart(o.charging,lease.charging,distance);
            if(o.linked>=0)movePart(o.linked,lease.linked,distance/o.rifle.stroke*o.rifle.linkedStroke);
        }
        o.sk[0x30]|=3;
    }
    ReleaseSRWLockExclusive(&lock);
}
static bool PresentationPart(uint8_t* gfx,int bone,fc2vr::presentation::ReloadAmmoPresentation& out) {
    AcquireSRWLockShared(&lock);
    const auto& v=visual;const auto now=GetTickCount64();
    const bool pouch=v.magazine==Magazine::Pouch&&v.settledPouch;
    const bool found=v.time&&now>=v.time&&now-v.time<150&&(v.magazine==Magazine::Hand||pouch)
        &&bone>=0&&bone==v.owner.mag&&gfx==v.owner.gfx&&v.owner.weapon==g_curWeapon&&Graph(v.owner);
    if(found) {
        out={};out.active=out.visible=true;out.held=!pouch;out.magazinePouch=pouch;
        out.grip=v.magazineGrip;
        if(pouch)out.pouch=v.pouch;
    }
    ReleaseSRWLockShared(&lock);
    return found;
}
static M4 MagazineOnWrist(const fc2vr::presentation::Matrix& grip,const M4& wrist) {
    M4 offset;memcpy(offset.m,grip.data(),64);
    return Mul(offset,wrist);
}
static bool HeldMagazineWorld(const fc2vr::presentation::Matrix& grip,M4& target) {
    M4 wrist;
    if(!native_throw::BoneWorld(g_slot[20],wrist))return false;
    target=MagazineOnWrist(grip,wrist);return true;
}
static bool MagazineWellReach(const M4& gun,const M4& well,const M4& held,float scale) {
    using namespace fc2vr::tracking;
    const auto delta=Subtract(Read3(held.m[3]),Read3(well.m[3]));
    const float x=DotProduct(delta,Read3(gun.m[0]));
    const float y=DotProduct(delta,Read3(gun.m[1]));
    const float z=DotProduct(delta,Read3(gun.m[2]));
    // The carried magazine enters a short region under the native well.
    const float radius=.085f*scale;
    return x*x+y*y<radius*radius && z>-.12f*scale && z<.05f*scale;
}
static bool TrackedHands(const Frame& f) {
    return f.handValid && f.handAuthority && !f.handSynth && f.leftValid && f.leftAuthority
        && !f.leftSynth && !f.twoHand && xr::InputCurrent(f.source,0) && xr::InputCurrent(f.source,1) && (Mode() || (DriverMode() && controls::DrivingSidearm()));
}
static bool CurrentVisual(const Visual& v,const Frame& f) {
    const auto now=GetTickCount64();
    return v.time && now>=v.time && now-v.time<150 && v.owner.weapon==f.weapon && f.weapon==g_curWeapon
        && v.generation==f.source.generation && v.leftGeneration==f.source.handGeneration[0]
        && v.rightGeneration==f.source.handGeneration[1];
}
static const fc2vr::presentation::NativePistolPose* HandPose(const Frame& f,M4* wristFromRight=nullptr,
    float* gripBlend=nullptr,fc2vr::presentation::NativePistolPose* blended=nullptr,bool* trigger=nullptr) {
    if(!grasp || !TrackedHands(f))return nullptr;
    AcquireSRWLockShared(&lock);
    const auto& v=visual;
    const fc2vr::presentation::NativePistolPose* pose=nullptr;
    const float squeeze=v.charging && v.chargingTrigger?f.lTrigger:f.lSqueeze;
    if(squeeze>.35f && CurrentVisual(v,f) && (v.charging || v.magazine==Magazine::Hand) && Graph(v.owner)) {
        if(v.charging) {
            pose=chargingPoses.Find(v.owner.key);
            if(gripBlend)*gripBlend=fc2vr::presentation::ChargingGripBlend(GetTickCount64()-v.chargingSince);
            if(trigger)*trigger=v.chargingTrigger;
        } else if(v.magazineBlend==0) {
            pose=magazinePickupPoses.Find(v.owner.key);
        } else if(v.blendedMagazine.weaponKey && blended) {
            *blended=v.blendedMagazine;
            pose=blended;
        } else pose=magazinePoses.Find(v.owner.key);
        if(wristFromRight) {
            if(v.wristLocked && pose)*wristFromRight=v.chargingFromRight;
            else pose=nullptr;
        }
    }
    ReleaseSRWLockShared(&lock);
    return pose;
}
static bool NearCharging(const Frame& f,fc2vr::tracking::Vec3 point,float radius) {
    using namespace fc2vr::tracking;
    const auto delta=Subtract(f.game.Position(Read3(f.lgripO)),point);
    const float r=radius*f.worldScale;
    return DotProduct(delta,delta)<r*r;
}
static bool NearReceiver(const Frame& f,const Owner& o,const M4& part,const M4& gun) {
    using namespace fc2vr::presentation;
    using namespace fc2vr::tracking;
    const auto bolt=Read3(part.m[3]);
    if(BoxMagazinePistol(o.key)) {
        const auto delta=Subtract(f.game.Position(Read3(f.lgripO)),bolt);
        return PistolSlideReach(delta,Read3(gun.m[1]),Read3(gun.m[2]),f.worldScale,o.rifle.reach);
    }
    if(o.key!=DragunovKey)return NearCharging(f,bolt,o.rifle.reach);
    Matrix transform;memcpy(transform.data(),part.m,64);
    const auto foregrip=PosePoint(transform,DragunovForegripFromBolt);
    const auto forward=Subtract(PosePoint(transform,DragunovForwardFromBolt),bolt);
    const auto hand=f.game.Position(Read3(f.lgripO));
    return DragunovBoltSide(Subtract(hand,foregrip),Subtract(bolt,foregrip),forward,f.worldScale);
}
static bool ClaimsChargingReach(const Frame& f,bool forTrigger=false) {
    if(!active || !TrackedHands(f))return false;
    AcquireSRWLockShared(&lock);
    const auto& v=visual;
    const bool pistolSlide=fc2vr::presentation::BoxMagazinePistol(v.owner.key) && v.magazine==Magazine::Installed;
    const bool eligible=pistolSlide || (v.canCharge && (forTrigger || !g_c.chargingWithTrigger));
    const bool inReach=eligible && CurrentVisual(v,f) && NearReceiver(f,v.owner,v.chargeWorld,v.chargeGun);
    ReleaseSRWLockShared(&lock);
    return inReach;
}
static void Tick(const Frame& f) {
    using namespace fc2vr::presentation;
    Restore();Owner o;
    const bool owned=CurrentOwner(o);
    if(!owned) {
        AcquireSRWLockExclusive(&lock);for(auto& e:entries)e.state.CancelGesture();visual={};current=-1;
        if(controls::LoadingControls() || UnlimitedLoadedAmmo())for(auto& e:entries)e={};ReleaseSRWLockExclusive(&lock);
        active=busy=grasp=blocked=0;ejectRequest=0;ejectOwner=nullptr;return;
    }
    const int clip=*(int*)(o.controller+0x20),jam=*(int*)(o.controller+0x18);
    auto props=*(uint8_t**)(o.controller+4);
    if(clip<0||clip>100||!Readable(props,0xA8)){active=busy=grasp=blocked=0;return;}
    const int available=reserve(o.controller+8,nullptr,props+0x88);
    fc2vr::body_gear::Pouch pouch{};bool chest=false;const bool pouchValid=controls::PistolMagazinePouch(pouch,chest);
    const bool tracked=f.handValid&&f.leftValid&&f.handAuthority&&f.leftAuthority&&!f.handSynth&&!f.leftSynth
        &&xr::InputCurrent(f.source,0)&&xr::InputCurrent(f.source,1)&&std::isfinite(f.worldScale)&&f.worldScale>.01f;
    float delta[3];for(int i=0;i<3;++i)delta[i]=(f.lgripO[i]-f.gripO[i])/f.worldScale;
    const float back=Dot3(delta,f.aimB);
    fc2vr::pistol::Input input;input.allowed=f.weapon==o.weapon&&jam==0&&!controls::PhysicalThrowClaimed(0)&&!g_climbWas;
    const bool inCar=controls::VehicleMode()==1;
    const bool onWheel=inCar && (controls::WheelHands()&1u);
    if(inCar && !controls::DrivingSidearm()) input.allowed=false;
    input.tracked=tracked;input.reload=InterlockedExchange(&ejectRequest,0)!=0&&ejectOwner==o.weapon;ejectOwner=nullptr;input.grip=f.lSqueeze>.55f;
    // Reach the native parts, including the user's saved pistol hold offset.
    M4 weaponWorld;
    memcpy(weaponWorld.m,o.gfx+0x170,64);
    input.chest=!onWheel&&pouchValid&&chest&&!f.twoHand&&f.lTrigger<.15f;
    input.relativeBack=back;
    const bool boltAction=o.key==M1903Key;
    if(boltAction) {
        using namespace fc2vr::tracking;
        M4 root;memcpy(root.m,o.bones[0].model,64);
        const auto gun=Mul(root,weaponWorld);
        const auto hand=Scale(Subtract(f.game.Position(Read3(f.lgripO)),Read3(gun.m[3])),1/f.worldScale);
        input.relativeBack=-DotProduct(hand,Read3(gun.m[1]));
        input.boltLift=DotProduct(hand,Read3(gun.m[2]));
        input.rightTrigger=f.rTrigger>.35f;
    }
    input.stroke=o.rifle.stroke;input.rackThreshold=o.rifle.rackThreshold;
    if(controls::AmmoPouchAdjusting())input.allowed=false;
    input.clip=clip;input.reserve=available;input.generation=f.source.generation;input.leftGeneration=f.source.handGeneration[0];input.rightGeneration=f.source.handGeneration[1];
    AcquireSRWLockExclusive(&lock);
    int idx=-1;for(int i=0;i<int(sizeof entries/sizeof *entries);++i)if(Same(entries[i].owner,o)){idx=i;break;}
    if(idx<0){for(int i=0;i<int(sizeof entries/sizeof *entries);++i)if(!entries[i].owner.weapon||!Graph(entries[i].owner)){idx=i;break;}}
    if(idx<0){ReleaseSRWLockExclusive(&lock);active=busy=grasp=blocked=0;return;}
    auto& entry=entries[idx];if(!Same(entry.owner,o)){entry={};entry.owner=o;entry.state.Init(clip,boltAction);}
    const auto* installedMag=o.bones[o.mag].model;
    if(lease.valid && Same(lease.owner,o) && lease.mag.moved
        && !memcmp(installedMag,lease.mag.written,64))installedMag=lease.mag.original;
    M4 magModel;memcpy(magModel.m,installedMag,64);
    const auto magWorld=Mul(magModel,weaponWorld);
    const auto* insertPose=magazinePoses.Find(o.key);
    const auto* pickupPose=!o.rifle.key && insertPose?magazinePickupPoses.Find(o.key):nullptr;
    const bool seatByMagazine=o.rifle.seatByMagazine || (!o.rifle.key && insertPose);
    const auto insertGrip=MagazineOffset(o.key);
    auto shownGrip=insertGrip;
    float insertBlend=1;
    M4 heldWrist,held;
    const bool haveHeld=tracked && entry.state.magazine==Magazine::Hand && native_throw::BoneWorld(g_slot[20],heldWrist);
    if(haveHeld) {
        held=MagazineOnWrist(insertGrip,heldWrist);
        if(pickupPose) {
            const auto fromWell=fc2vr::tracking::Subtract(Read3(held.m[3]),Read3(magWorld.m[3]));
            insertBlend=input.chest?0:MagazineInsertionBlend(fromWell,f.worldScale);
            if(insertBlend<1) {
                shownGrip=insertBlend==0?pickupPose->wrist:hold_detail::Blend(pickupPose->wrist,insertGrip,insertBlend);
                held=MagazineOnWrist(shownGrip,heldWrist);
            }
        }
    }
    if(seatByMagazine) {
        M4 root;memcpy(root.m,o.bones[0].model,64);
        input.well=haveHeld && insertBlend==1 && MagazineWellReach(Mul(root,weaponWorld),magWorld,held,f.worldScale);
    } else input.well=NearCharging(f,Read3(magWorld.m[3]),.10f);
    const auto* chargingRest=o.bones[o.charging].model;
    if(lease.valid && Same(lease.owner,o) && lease.charging.moved
        && !memcmp(chargingRest,lease.charging.written,64))chargingRest=lease.charging.original;
    const auto originalPart=PartAt(o,chargingRest,0);
    const bool pistol=!o.rifle.key;
    auto chargingWorld=[&](float travel){
        const auto model=boltAction?M1903BoltModel(o,travel,0):PartAt(o,&originalPart.m[0][0],travel);
        return Mul(model,weaponWorld);
    };
    M4 rootModel;memcpy(rootModel.m,o.bones[0].model,64);
    const auto gun=Mul(rootModel,weaponWorld);
    input.chargeWithTrigger=g_c.chargingWithTrigger!=0;
    input.chargeTrigger=!onWheel && input.chargeWithTrigger && f.lTrigger>.35f && controls::ChargingTriggerClaimed(o.weapon);
    input.slide=!onWheel && !f.twoHand && (input.chargeWithTrigger?input.chargeTrigger
        :NearReceiver(f,o,chargingWorld(entry.state.SlideRest(pistol)),gun));
    if(entry.state.racking && entry.state.chargeWithTrigger && f.lTrigger>.35f && !input.chargeTrigger)
        entry.state.CancelCharge();
    input.grip=f.lSqueeze>(entry.state.down?.35f:.6f);
    const bool wasCharging=entry.state.racking;
    current=idx;auto result=entry.state.Step(input);
    if(entry.state.racking && !wasCharging)entry.chargingSince=GetTickCount64();
    if(result.eject){entry.ejected=magWorld;entry.ejectTime=GetTickCount64();}
    if(boltAction && result.slidePulled)
        entry.casing.Rear(reinterpret_cast<uintptr_t>(o.weapon),entry.casingCycle);
    ReleaseSRWLockExclusive(&lock);
    int after=clip;bool inserted=false;
    if(result.insert && Graph(o)) {
        const int need=missing(o.controller,nullptr);
        inserted=fc2vr::pistol::InsertAmmo(clip,need,[&](int n){return debit(o.controller+8,nullptr,props+0x88,n);},
            [&](int n){setClip(o.weapon,nullptr,n);},after);
        // The raw clip setter omits the native reload cycle's next-jam roll.
        // Restore that gameplay step without replaying its automatic reload.
        if(inserted&&!ReplanNativeJam(reinterpret_cast<uintptr_t>(o.weapon)))LOG("reload-164: pistol jam planning unavailable");
    }
    AcquireSRWLockExclusive(&lock);
    if(inserted)entry.state.Inserted(after);
    const auto state=entry.state;active=1;busy=state.magazine!=Magazine::Installed||!state.chamber;
    grasp=state.magazine==Magazine::Hand||state.racking;blocked=!state.CanFire(after);visual={};
    const bool pouchAdjustment=controls::AmmoPouchAdjusting()&&jam==0&&state.magazine==Magazine::Pouch;
    if(f.weapon==o.weapon && !jam) {
        visual.owner=o;visual.time=GetTickCount64();visual.pull=state.VisualTravel(pistol,o.rifle.stroke);
        visual.boltTurn=state.bolt.turn;
        visual.generation=input.generation;visual.leftGeneration=input.leftGeneration;visual.rightGeneration=input.rightGeneration;
        visual.canCharge=state.CanRack(after);
        if(visual.canCharge || pistol) {
            visual.chargeWorld=chargingWorld(state.SlideRest(pistol));
            visual.chargeGun=gun;
        }
    }
    if(tracked && input.allowed && state.racking) {
        visual.charging=true;
        visual.chargingTrigger=input.chargeWithTrigger;
        visual.chargingSince=entry.chargingSince;
        const auto* authored=haveChargingAnchors?chargingPoses.Find(o.key):nullptr;
        M4 nativeOffset;
        if(authored && NativeWristOffset(o,nativeOffset)) {
            M4 grip;memcpy(grip.m,authored->wrist.data(),64);
            auto part=boltAction?M1903BoltModel(o,visual.pull,visual.boltTurn)
                :PartAt(o,&originalPart.m[0][0],visual.pull);
            part.m[0][3]=part.m[1][3]=part.m[2][3]=0;part.m[3][3]=1;
            visual.chargingFromRight=Mul(grip,Mul(part,nativeOffset));visual.wristLocked=true;
        }
    }
    if(tracked && (input.allowed||pouchAdjustment) && state.magazine!=Magazine::Installed
        && (state.magazine==Magazine::Hand||pouchValid)) {
        visual.magazine=state.magazine;
        M4 target{};
        if(state.magazine==Magazine::Hand) {
            // Use the same posed wrist as the visible fingers. Controller aim
            // axes omit saved hand rotation and wrist-to-palm compensation.
            if(result.pickup && pickupPose) { shownGrip=pickupPose->wrist;insertBlend=0; }
            if(haveHeld)target=held;
            else if(!HeldMagazineWorld(shownGrip,target))visual.magazine=Magazine::Installed;
            visual.magazineBlend=insertBlend;
            if(pickupPose && insertBlend>0 && insertBlend<1
                && BlendGripFingers(pickupPose->fingers,insertPose->fingers,insertBlend,visual.blendedMagazine.fingers))
                visual.blendedMagazine.weaponKey=o.key;
        } else {
            const float elapsed=float(visual.time-entry.ejectTime)*.001f;
            if(entry.ejectTime && elapsed<.25f) {
                target=entry.ejected;target.m[3][2]-=.4f*elapsed+4.9f*elapsed*elapsed;
            } else {
                const auto pose=fc2vr::body_gear::Upright(pouch.world);
                memcpy(target.m,pose.data(),64);
                // Every settled box magazine follows the same rendered
                // Spine2 attachment, regardless of its insertion mechanic.
                visual.settledPouch=true;
                visual.pouch=pouch;
            }
        }
        visual.magazineGrip=shownGrip;
        visual.target=target;
    }
    ReleaseSRWLockExclusive(&lock);
    if(inserted)PlayPistolReloadCue(fc2vr::pistol::Cue::Insert);
    if(result.slidePulled)PlayPistolReloadCue(fc2vr::pistol::Cue::Pull);
    if(result.racked)PlayPistolReloadCue(fc2vr::pistol::Cue::Release);
    if(result.eject||result.pickup||inserted||result.racked){xr::Haptic(result.eject?1:0,.55f,.045f);LOG("pistol-154: eject=%d pickup=%d insert=%d rack=%d clip=%d reserve=%d chamber=%d",result.eject,result.pickup,inserted,result.racked,after,available,state.chamber);}
}
static bool BeforeFire(void* strategy,void* pawn) {
    Owner o;if(pawn!=g_pawn||!CurrentOwner(o)||!Readable(strategy,0x54)||*(uint8_t**)((uint8_t*)strategy+0x40)!=o.weapon)return true;
    AcquireSRWLockShared(&lock);const bool allow=current<0||!Same(entries[current].owner,o)||entries[current].state.CanFire(*(int*)(o.controller+0x20));ReleaseSRWLockShared(&lock);return allow;
}
static void BeginBoltCasing(void* strategy,void* pawn,int before) {
    Owner o;
    if(before<=0 || !Mode() || pawn!=g_pawn || !Inspect(o) || o.key!=M1903Key
        || !Readable(strategy,0x54) || *(uint8_t**)((uint8_t*)strategy+0x40)!=o.weapon
        || *(int*)(o.controller+0x18)!=0)return;
    AcquireSRWLockExclusive(&lock);
    if(current>=0 && Same(entries[current].owner,o) && entries[current].state.CanFire(before)) {
        auto& entry=entries[current];
        entry.casing.BeginShot(reinterpret_cast<uintptr_t>(o.weapon),++entry.casingCycle,
            fc2vr::weapons::CasingKind::M1903);
    }
    ReleaseSRWLockExclusive(&lock);
}
static void AfterFire(void* strategy,void* pawn,int before) {
    Owner o;if(pawn!=g_pawn||!Inspect(o)||!Readable(strategy,0x54)||*(uint8_t**)((uint8_t*)strategy+0x40)!=o.weapon)return;
    const int after=*(int*)(o.controller+0x20);
    const bool fired=before>0 && after==before-1;
    AcquireSRWLockExclusive(&lock);
    if(current>=0 && Same(entries[current].owner,o)) {
        auto& entry=entries[current];
        if(fired) {
            entry.state.Shot(after);blocked=!entry.state.CanFire(after);
            const auto identity=reinterpret_cast<uintptr_t>(o.weapon);
            if(entry.casing.ConfirmShot(identity,entry.casingCycle)) {
                // Empty-shot animations may omit the regular cycle event.
                // Supply its authored values if Fire did not deliver it.
                using fc2vr::weapons::CasingKind;
                fc2vr::weapons::CasingDescriptor fallback;
                std::strcpy(fallback.text[0],fc2vr::weapons::CasingParticle(CasingKind::M1903));
                std::strcpy(fallback.text[1],"FX_CASING");
                std::strcpy(fallback.text[3],fc2vr::weapons::CasingPart(CasingKind::M1903));
                entry.casing.Capture(identity,entry.casingCycle,fallback);
            }
        } else entry.casing.CancelShot(reinterpret_cast<uintptr_t>(o.weapon),entry.casingCycle);
    }
    ReleaseSRWLockExclusive(&lock);
}
static bool CaptureBoltCasing(const Owner& owner,const fc2vr::weapons::CasingDescriptor& descriptor) {
    AcquireSRWLockExclusive(&lock);
    const bool captured=current>=0 && Same(entries[current].owner,owner)
        && entries[current].casing.Capture(reinterpret_cast<uintptr_t>(owner.weapon),entries[current].casingCycle,descriptor);
    ReleaseSRWLockExclusive(&lock);
    return captured;
}
static bool TakeBoltCasing(const Owner& owner,fc2vr::weapons::CasingDescriptor& descriptor) {
    AcquireSRWLockExclusive(&lock);
    const bool ready=current>=0 && Same(entries[current].owner,owner)
        && entries[current].casing.Take(reinterpret_cast<uintptr_t>(owner.weapon),entries[current].casingCycle,descriptor);
    ReleaseSRWLockExclusive(&lock);
    return ready;
}
static void Install(uintptr_t base,bool known,PatchFn patch) {
    supported=0;
    if(!known||!g_pumpSupported)return;
    pistol_audio::Load();
    const bool gog=gameaddr::Detect()==gameaddr::GOG;
    missing=(Query)(base+(gog?0x12F000:0x12FBD0));reserve=(Reserve)(base+(gog?0x18BBF0:0x18DD40));debit=(Debit)(base+(gog?0x18BA90:0x18DBE0));setClip=(SetClip)(base+(gog?0x12DDB0:0x12E960));
    static const uint8_t can[]={0x56,0x8B,0xF1,0x8B,0x46,0x04,0x83,0x78,0x50,0x02,0x75,0x04,0x32,0xC0,0x5E,0xC3};
    uint8_t cycle[]={0x83,0xEC,0x38,0x53,0x55,0x56,0x8B,0xF1,0x57,0x8D,0x4C,0x24,0x10,0xE8,0xAE,0xFC,0xFF,0xFF,0x8B,0x46,0x04,0x80,0xB8,0xA4,0,0,0,0,0x74,0x08,0x8B,0x80,0x8C,0,0,0};
    uint8_t jam[]={0x8B,0x06,0x8B,0x48,0x24,0xE8,0x47,0xD5,0xFF,0xFF,0x8B,0,0x51,0x8B,0xCC,0x89,0x01,0x8B,0x55,0,0x8B,0x42,0x78,0x8B,0xCD,0xFF,0xD0,0x8B,0xC8,0xE8,0x3F,0xC2,0x16,0};
    static_assert(sizeof jam==34,"jam animation seam ends before native cleared gameplay events");
    if(gog){cycle[14]=0x0E;cycle[15]=0xFD;jam[30]=0xAF;jam[31]=0xAF;}
    const uintptr_t eligibility=base+(gog?0x12F220:0x12FDF0),commit=base+(gog?0x131140:0x131D70),request=base+(gog?0x130BDF:0x1317AF);
    auto matches=[](uintptr_t at,const uint8_t* bytes,size_t size){return Readable((void*)at,size)&&memcmp((void*)at,bytes,size)==0;};
    // Validate the full dispatch (including its release call) before changing
    // any site. Unknown/partial installations leave all predicates inactive.
    if(!matches(eligibility,can,sizeof can)||!matches(commit,cycle,sizeof cycle)||!matches(request,jam,sizeof jam))return;
    auto stub=(uint8_t*)VirtualAlloc(nullptr,96,MEM_COMMIT|MEM_RESERVE,PAGE_READWRITE);if(!stub)return;
    const auto code=fc2vr::reload::MakeJamAnimationGate(uint32_t(uintptr_t(stub)),uint32_t(uintptr_t(&SkipJamAnimation)),uint32_t(request+5),uint32_t(request+sizeof jam));
    memcpy(stub,code.bytes.data(),code.size);DWORD previous=0;
    if(!VirtualProtect(stub,96,PAGE_EXECUTE_READ,&previous)){VirtualFree(stub,0,MEM_RELEASE);return;}
    FlushInstructionCache(GetCurrentProcess(),stub,code.size);
    void* unused=nullptr;
    const bool jamGate=patch(request,jam,5,stub,&unused);
    if(!jamGate){VirtualFree(stub,0,MEM_RELEASE);return;}
    const bool cycleGate=patch(commit,cycle,6,(void*)&HookReloadCycle,(void**)&originalReloadCycle);
    const bool canGate=patch(eligibility,can,6,(void*)&HookCanReload,(void**)&originalCanReload);
    supported=jamGate&&cycleGate&&canGate;
    LOG("reload-161: manual reload guards eligibility=%d jam-animation=%d cycle=%d supported=%d",canGate,jamGate,cycleGate,supported);
}
}
bool ManualPistolReloadActive(){return manual_pistol::active!=0;}
bool ManualPistolLeftBusy(){return manual_pistol::busy!=0;}
bool ManualPistolGrasp(){return manual_pistol::grasp!=0;}
bool ManualPistolReloadInput(){
    manual_pistol::Owner owner;
    return (manual_pistol::active || manual_pistol::DriverMode()) && manual_pistol::CurrentOwner(owner) && !WeaponJammed();
}
uint8_t FilterManualPistolTrigger(uint8_t trigger){
    if(!trigger||!manual_pistol::active||!manual_pistol::blocked)return trigger;
    manual_pistol::Owner owner;
    if(!manual_pistol::CurrentOwner(owner))return trigger;
    AcquireSRWLockShared(&manual_pistol::lock);
    const int index=manual_pistol::current;
    const bool blocked=index>=0&&manual_pistol::Same(manual_pistol::entries[index].owner,owner)
        &&manual_pistol::blocked;
    ReleaseSRWLockShared(&manual_pistol::lock);
    return blocked?0:trigger;
}
static bool PistolReloadButton(){if(!ManualPistolReloadInput())return false;manual_pistol::ejectOwner=g_curWeapon;InterlockedExchange(&manual_pistol::ejectRequest,1);return true;}
static void PistolReloadTick(const Frame& f){manual_pistol::Tick(f);}
