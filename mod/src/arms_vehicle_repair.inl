namespace repair = fc2vr::vehicle_repair;
using RepairResolve = void (__fastcall *)(const uint64_t*,void*,Handle**);
using RepairEligible = bool (__thiscall *)(void*,void*);
using RepairSteps = float (__thiscall *)(void*,void*,const uint32_t*,float,unsigned);
using RepairDamage = bool (__thiscall *)(void*,float);
using RepairStatus = int (__thiscall *)(void*);
using RepairPrompt = bool (__fastcall *)(void*,void*,void*);
using RepairPublish = void (__fastcall *)(uint8_t*,void*);
static RepairPrompt g_nativeRepairPrompt=nullptr;
static RepairPublish g_nativeRepairPublish=nullptr;
static RepairPublish g_vehiclePartPublisher=nullptr;
static std::atomic<bool> g_repairEnabled{false},g_repairModels{false};
enum class RepairCue : unsigned { HoodOpen, HoodClose, Drive, Return };
static constexpr std::array<uint32_t,4> RepairSoundPackages{0x004b884c,0x004b884b,0x004b286d,0x004b286c};
static fc2vr::weapons::NativeCueLease<RepairSoundPackages> g_repairAudio;
static bool g_repairAudioInstalled=false, g_vehicleHealthProbeReady=false;
static SRWLOCK g_repairVisualLock=SRWLOCK_INIT;
static RepairVisual g_repairVisual;
static std::atomic<Bone*> g_repairHoodBones{nullptr};
static std::atomic<uint8_t*> g_repairHoodGraphics{nullptr};
static std::atomic<uint32_t> g_repairHandsUntil{0};
static float g_repairHoodAngle=0,g_repairHoodRest=0;
static const repair::Profile* g_repairHoodProfile=nullptr;
static int g_repairHoodCount=0;
static uint64_t g_repairVisualTick=0;
static uint64_t g_repairHoodRevision=0,g_repairHoodPublished=0;
static bool g_repairHoodOpenPublished=false;
static bool g_repairHoodMotionPublished[2]{};
static repair::GripWindow g_repairGrip[2];
static repair::Approach g_repairApproach;
static fc2vr::tracking::Vec3 g_repairReach;
static uint64_t g_repairReachAt=0,g_repairReachEpoch=0;
static uint64_t g_repairNearby=0,g_nextRepairScan=0;
static uint64_t g_repairOffer=0,g_repairOfferAt=0,g_repairOfferEpoch=0;
static fc2vr::presentation::NativePistolPoses g_nativeRepairPoses;
static constexpr uint32_t RepairPoseKey=0x79b18f6c;

struct ManualRepair {
    repair::Repair action;
    repair::Rig hatch{};
    uint64_t withdrawnAt=0;
    uint64_t loadingEpoch=0;
    uint64_t target=0;
    uint64_t sample=0;
    uint64_t closingSince=0;
    uint64_t openingSoundUntil=0;
    fc2vr::authority::Stamp stamp{};
    unsigned strokes=0;
    float hoodRest=0;
    bool ownsHolster=false, suspended=false, closingByHand=false, openingSound=false;
    bool neutralRequired[2]{};
};
static ManualRepair g_repair;
// Input captures the committed Repair offer. Only the player's update may start the session.
static GripUseTarget g_requestedRepair;
static uint64_t g_requestedRepairEpoch=0;
static std::atomic<bool> g_haveRepairRequest{false};
bool RequestSelectedRepair(uint64_t expected) {
    if(!VehicleRepairRequested() || !g_c.handGrab || !g_repairModels.load() || !g_csInit) return false;
    Lock();
    const bool selected=g_gripTarget.manualRepair && (!expected || expected==g_gripTarget.id)
        && GetTickCount64()-g_gripTarget.tick<250;
    if(selected) {
        g_requestedRepair=g_gripTarget;
        g_requestedRepairEpoch=g_loadingEpoch.load();
        g_haveRepairRequest.store(true);
    }
    Unlock();
    return selected;
}
static uint64_t TakeRequestedRepair(const uint8_t* player) {
    if(!g_haveRepairRequest.load()) return 0;
    Lock();
    const bool current=g_requestedRepair.manualRepair && g_requestedRepair.player==player
        && g_gripTarget.player==player && g_gripTarget.manualRepair && g_gripTarget.id==g_requestedRepair.id
        && GetTickCount64()-g_requestedRepair.tick<250 && g_requestedRepairEpoch==g_loadingEpoch.load();
    const uint64_t id=current?g_requestedRepair.id:0;
    g_requestedRepair={};g_haveRepairRequest.store(false);
    Unlock();
    return id;
}

bool VehicleRepairSupported() {return g_nativeRepairPrompt!=nullptr;}
static void ApplyRepairPreference(bool enabled) {
    g_c.manualVehicleRepair=enabled;
    g_repairEnabled.store(enabled && VehicleRepairSupported());
}
bool VehicleRepairRequested() { return g_repairEnabled.load(); }
bool VehicleRepairOwnsHands() {
    const auto until=g_repairHandsUntil.load();
    return until && int32_t(until-GetTickCount())>0;
}
fc2vr::tracking::Vec3 VehicleRepairReach() {
    if(LoadingTransition() || !controls::NormalControls() || controls::MenuControls()
        || controls::MapOpen() || controls::VehicleMode()) return {};
    AcquireSRWLockShared(&g_repairVisualLock);
    const auto offset=g_repairReachAt && GetTickCount64()-g_repairReachAt<200
        && g_repairReachEpoch==g_loadingEpoch.load() ? g_repairReach : fc2vr::tracking::Vec3{};
    ReleaseSRWLockShared(&g_repairVisualLock);
    return offset;
}
void SetVehicleRepairVisualReady(bool ready) { g_repairModels.store(ready); }
static bool ReadRepairState(RepairVisual& visual) {
    if(LoadingTransition() || !controls::NormalControls() || controls::MapOpen() || controls::MenuControls()
        || controls::PassiveRide() || controls::VehicleMode()) return false;
    AcquireSRWLockShared(&g_repairVisualLock);
    const bool valid=g_repairVisualTick && GetTickCount64()-g_repairVisualTick<300
        && (g_repairHoodOpenPublished || (g_repairHoodProfile && g_repairHoodProfile->ExposedEngine()))
        && g_repairVisual.shown;
    if(valid) visual=g_repairVisual;
    ReleaseSRWLockShared(&g_repairVisualLock);
    return valid;
}
static repair::Point RepairPoint(fc2vr::tracking::Vec3 v) { return {v.x,v.y,v.z}; }
static repair::Hand RepairHand(const Frame& f,int side) {
    const auto* right=side?f.aimR:f.laimR;
    const auto* up=side?f.aimU:f.laimU;
    const auto* back=side?f.aimB:f.laimB;
    const auto* contact=side?f.gripO:f.lgripO;
    const auto x=RepairPoint(f.game.Direction(Read3(right)));
    const auto y=RepairPoint(f.game.Direction(Read3(up)));
    const auto z=RepairPoint(f.game.Direction(Read3(back)));
    const auto p=RepairPoint(f.game.Position(Read3(contact)));
    const auto offset=side ? x*g_c.handOfs[0]+y*g_c.handOfs[1]+z*g_c.handOfs[2] : repair::Point{};
    const auto down=y*(-1.f);
    auto forward=z*(-1.f);
    if(side) {
        if(const auto* pose=g_nativeRepairPoses.Find(RepairPoseKey)) {
            // Native wrist +X runs from the wrist toward the knuckles.
            forward=repair::AlignedRatchetForward(down,forward,RepairPoint(Read3(pose->wrist.data())));
        }
    }
    return {p+offset,down,forward,false,false,false,contact[1],RepairPoint(f.game.Direction(Read3(contact)))};
}
bool ReadVehicleRepairVisual(RepairVisual& visual) {
    if(!ReadRepairState(visual)) return false;
    if(!visual.seated) {
        Frame f;
        Lock();f=g_frame;Unlock();
        if(f.valid && f.handValid && !f.handSynth && xr::InputCurrent(f.source,1))
            visual.tool=repair::Repair::HeldPose(RepairHand(f,1));
    }
    return true;
}
static bool MatchRightFingers(const fc2vr::presentation::NativePistolPose* pose,Bone* bones,int n,int right,int (&digits)[15]) {
    PistolGripPose live;
    if(!pose || !CapturePistolGrip(bones,n,g_slot[20],right,live))return false;
    for(auto& finger:live.local)finger=fc2vr::presentation::MirrorFinger(finger);
    if(!fc2vr::presentation::NativePistolFits(*pose,live.local))return false;
    memcpy(digits,live.right,sizeof digits);
    return true;
}
static bool ApplyRepairWrist(Bone* bones,int n,M4* world,int right,const Frame& f,const float* origin,int (&digits)[15]) {
    RepairVisual visual;
    if(f.weapon || f.twoHand || f.map || f.phone || !f.handValid || f.handSynth
        || !xr::InputCurrent(f.source,1) || !ReadRepairState(visual)
        || (visual.seated && (!visual.holding || f.rSqueeze<=.35f))) return false;
    const auto free=repair::Repair::HeldPose(RepairHand(f,1));
    auto tool=visual.seated?visual.tool:free;
    if(visual.seated) {
        const repair::Point offset{origin[0],origin[1],origin[2]};
        tool.handle=tool.handle-offset;
    }
    if(!repair::Near(tool.handle,free.handle,.27f)) return false;
    const auto* pose=g_nativeRepairPoses.Find(RepairPoseKey);
    if(!MatchRightFingers(pose,bones,n,right,digits))return false;
    const float x[]{tool.x.x,tool.x.y,tool.x.z},y[]{tool.y.x,tool.y.y,tool.y.z},z[]{tool.z.x,tool.z.y,tool.z.z};
    const float handle[]{tool.handle.x,tool.handle.y,tool.handle.z};
    M4 authored,inverse;
    memcpy(authored.m,pose->wrist.data(),64);
    if(!Inv(world[right],inverse)) {digits[0]=0;return false;}
    SubtreeXform(world,bones,n,right,Mul(inverse,Mul(authored,FromRows(x,y,z,handle))));
    return visual.seated;
}
static void ApplyRightFingers(const fc2vr::presentation::NativePistolPose* pose,M4* world,int right,const int (&digits)[15]) {
    if(!pose || !digits[0]) return;
    for(int f=0;f<15;++f) {
        M4 relative;memcpy(relative.m,pose->fingers[f].data(),64);
        world[digits[f]]=Mul(relative,world[right]);
    }
}
static void ApplyRepairFingers(M4* world,int right,const int (&digits)[15]) {
    ApplyRightFingers(g_nativeRepairPoses.Find(RepairPoseKey),world,right,digits);
}
static bool DirtyRepairHood(uint8_t* gfx) {
    if(!gfx || IsBadReadPtr(gfx+0x3c,2) || !(gfx[0x3d]&1)
        || IsBadWritePtr(gfx+0x3c,1) || IsBadWritePtr(gfx+0x110,1)) return false;
    gfx[0x110]|=1;
    gfx[0x3c]|=1;
    return true;
}
static void RefreshRepairHoodParts(uint8_t* gfx);
static void PublishRepair(Bone* bones,float angle,float rest=0,const RepairVisual& visual={},uint8_t* gfx=nullptr,
    const repair::Profile* profile=nullptr,int count=0) {
    AcquireSRWLockExclusive(&g_repairVisualLock);
    const bool newOwner=gfx!=g_repairHoodGraphics.load() || bones!=g_repairHoodBones.load();
    if(newOwner) {
        g_repairHoodOpenPublished=false;
        g_repairHoodMotionPublished[0]=g_repairHoodMotionPublished[1]=false;
    }
    if(newOwner || angle!=g_repairHoodAngle) {
        ++g_repairHoodRevision;
    }
    const bool pending=g_repairHoodPublished!=g_repairHoodRevision;
    g_repairVisual=visual;
    g_repairHoodBones.store(bones);
    g_repairHoodGraphics.store(gfx);
    g_repairHoodProfile=profile;
    g_repairHoodCount=count;
    g_repairHoodAngle=angle;
    g_repairHoodRest=rest;
    g_repairVisualTick=GetTickCount64();
    ReleaseSRWLockExclusive(&g_repairVisualLock);
    if(pending && gfx) RefreshRepairHoodParts(gfx);
}
static bool RepairHoodPublished(bool open) {
    AcquireSRWLockShared(&g_repairVisualLock);
    const bool published=open?g_repairHoodOpenPublished:g_repairHoodPublished==g_repairHoodRevision;
    ReleaseSRWLockShared(&g_repairVisualLock);
    return published;
}
static void RetireRepair(uint8_t* player) {
    g_repairHandsUntil=0;
    if(g_repair.ownsHolster && player && g_lockEnt==player && !g_holdHolster && !g_userHolster && !g_climbWas)
        HolsterLock(player,false);
    g_repair={};
    for(auto& intent:g_repairGrip) intent.Consume();
    PublishRepair(nullptr,0);
    g_repairApproach={};
    g_repairNearby=g_nextRepairScan=0;
    AcquireSRWLockExclusive(&g_repairVisualLock);
    g_repairReach={};g_repairReachAt=0;g_repairOffer=0;
    ReleaseSRWLockExclusive(&g_repairVisualLock);
}
static const repair::Profile* RepairHoodRig(Bone* bones,int count) {
    if(!bones || count<3 || count>128 || IsBadReadPtr(bones,count*sizeof(Bone))) return nullptr;
    return repair::MatchProfile(bones,count);
}
static bool PoseRepairHood(Bone* bones,float angle) {
    const auto* profile=RepairHoodRig(bones,g_repairHoodCount);
    if(!profile || profile->ExposedEngine() || profile!=g_repairHoodProfile || IsBadWritePtr(bones+profile->hinge,3*sizeof(Bone))) return false;
    // The hierarchy hooks receive model matrices. Apply only to the hinge and
    // its two mesh states, around the authored hinge and vehicle-local X axis.
    const auto& hinge=bones[profile->hinge];
    const float* pivot=hinge.model+12;
    const float base=std::atan2(hinge.model[6],hinge.model[5]);
    if(!std::isfinite(base) || !std::isfinite(pivot[0]+pivot[1]+pivot[2])) return false;
    const float radians=std::remainder(g_repairHoodRest+angle-base,6.2831853f);
    if(std::fabs(radians)<.0001f) return true;
    const float right[]{1,0,0};
    const M4 delta=Mul(Mul(Translate(-pivot[0],-pivot[1],-pivot[2]),RotMat(right,radians)),
        Translate(pivot[0],pivot[1],pivot[2]));
    for(int i:{profile->hinge,profile->panel[0],profile->panel[1]}) {
        M4 model;
        memcpy(model.m,bones[i].model,64);
        const M4 posed=Mul(model,delta);
        memcpy(bones[i].model,posed.m,64);
    }
    return true;
}
static void ApplyRepairHood(Bone* bones) {
    if(!bones || g_repairHoodBones.load()!=bones) return;
    AcquireSRWLockExclusive(&g_repairVisualLock);
    if(g_repairHoodBones.load()==bones) PoseRepairHood(bones,g_repairHoodAngle);
    ReleaseSRWLockExclusive(&g_repairVisualLock);
}

struct RepairHoodPublication {
    uint64_t revision=0;
    int panel[2]{};
    M4 model[2]{};
};
// The native publisher copies the bone pose to visible parts only when both
// the graphics transform and the skeleton-to-parts transfer are dirty.
static RepairHoodPublication PublishRepairHoodParts(uint8_t* gfx) {
    RepairHoodPublication publication;
    if(!gfx || g_repairHoodGraphics.load()!=gfx || IsBadReadPtr(gfx+0x100,4)) return publication;
    AcquireSRWLockExclusive(&g_repairVisualLock);
    auto* bones=*reinterpret_cast<Bone**>(gfx+0x100);
    if(g_repairHoodGraphics.load()==gfx && g_repairHoodBones.load()==bones
        && PoseRepairHood(bones,g_repairHoodAngle) && DirtyRepairHood(gfx)) {
        publication.revision=g_repairHoodRevision;
        for(int i=0;i<2;++i) {
            publication.panel[i]=g_repairHoodProfile->panel[i];
            memcpy(publication.model[i].m,bones[publication.panel[i]].model,64);
        }
    }
    ReleaseSRWLockExclusive(&g_repairVisualLock);
    return publication;
}
static void CompleteRepairHoodParts(uint8_t* gfx,const RepairHoodPublication& publication) {
    if(!publication.revision || g_repairHoodGraphics.load()!=gfx || IsBadReadPtr(gfx+0x30,8)) return;
    const auto parts=*reinterpret_cast<uint8_t***>(gfx+0x30);
    const auto count=*reinterpret_cast<unsigned*>(gfx+0x34);
    if(!parts || !count || count>128 || IsBadReadPtr(parts,count*sizeof *parts)) return;
    unsigned visible=0;
    for(unsigned i=0;i<count;++i) {
        const auto* part=parts[i];
        if(!part || IsBadReadPtr(part,0x80) || !part[0x30]) continue;
        const auto bone=*reinterpret_cast<const int*>(part+8);
        const int panel=bone==publication.panel[0]?0:bone==publication.panel[1]?1:-1;
        if(panel<0) continue;
        if(memcmp(part+0x40,publication.model[panel].m,64)) return;
        ++visible;
    }
    if(!visible) return;
    AcquireSRWLockExclusive(&g_repairVisualLock);
    if(g_repairHoodGraphics.load()==gfx && publication.revision==g_repairHoodRevision) {
        g_repairHoodPublished=publication.revision;
        auto& motion=g_repairHoodMotionPublished[g_repairHoodOpenPublished?1:0];
        if(!motion && g_repairHoodAngle>.03f && g_repairHoodAngle<repair::Repair::HoodOpen-.035f) {
            motion=true;
            LOG("vehicle repair: %s hood motion published at %.1f degrees",
                g_repairHoodOpenPublished?"closing":"opening",g_repairHoodAngle*57.2958f);
        }
        if(!g_repairHoodOpenPublished && g_repairHoodAngle==repair::Repair::HoodOpen) {
            g_repairHoodOpenPublished=true;
            LOG("vehicle repair: open hood confirmed on %u visible parts",visible);
        }
    }
    ReleaseSRWLockExclusive(&g_repairVisualLock);
}
static void RefreshRepairHoodParts(uint8_t* gfx) {
    if(!g_nativeRepairPublish) return;
    // Stock simulation calls this publisher synchronously after entity updates.
    // A parked car may have no native graphics update while the hand moves.
    // Use the same path from the local game owner while its target handle is live.
    const auto publication=PublishRepairHoodParts(gfx);
    if(!publication.revision) return;
    g_nativeRepairPublish(gfx,nullptr);
    CompleteRepairHoodParts(gfx,publication);
}

static uintptr_t RepairAddress(uint32_t va) { return gameaddr::LocalAddress(g_base,va); }
static void* RepairComponent(uint8_t* entity,uint32_t descriptor) {
    return reinterpret_cast<void* (__thiscall *)(void*,const void*)>(RepairAddress(0x104d5530))(
        entity,reinterpret_cast<const void*>(RepairAddress(descriptor)));
}
struct RepairModel {
    uint8_t* graphics=nullptr;
    Bone* bones=nullptr;
    int count=0;
    const repair::Profile* profile=nullptr;
};
static RepairModel ReadRepairModel(uint8_t* entity) {
    if(!entity || IsBadReadPtr(entity+0x30,64)) return {};
    auto* gfx=static_cast<uint8_t*>(GetComp(entity,0x10fdf1ac));
    if(!gfx || GadgetEntity(gfx)!=entity || IsBadReadPtr(gfx+0x100,4)) return {};
    auto* skel=static_cast<uint8_t*>(reinterpret_cast<GetSkel_t>((*reinterpret_cast<void***>(gfx))[0x78/4])(gfx,nullptr));
    if(!skel || IsBadReadPtr(skel+0x20,16)) return {};
    auto* bones=*reinterpret_cast<Bone**>(skel+0x20);
    const int count=*reinterpret_cast<int*>(skel+0x2c);
    const auto* profile=RepairHoodRig(bones,count);
    if(!profile || *reinterpret_cast<Bone**>(gfx+0x100)!=bones) return {};
    return {gfx,bones,count,profile};
}
static uint64_t RepairId(const Handle* handle) {
    return handle && handle->ent?uint64_t(handle->idLo)|(uint64_t(handle->idHi)<<32):0;
}
static bool RepairContactTarget(const Handle* handle) {
    const auto id=RepairId(handle);
    return VehicleRepairRequested() && id && (id==g_repair.target || id==g_repairNearby || repair::TutorialCar(id));
}
static void* RepairHealth(uint8_t* entity) {
    if(!entity || !*reinterpret_cast<const uint32_t*>(RepairAddress(0x10f2d948))) return nullptr;
    return RepairComponent(entity,0x10f2d95c);
}
bool ReadVehicleHealth(uintptr_t entity, VehicleHealthSample& sample) {
    if(!g_vehicleHealthProbeReady || !entity || IsBadReadPtr(reinterpret_cast<void*>(entity),0x74)) return false;
    auto* data=static_cast<uint8_t*>(RepairHealth(reinterpret_cast<uint8_t*>(entity)));
    if(!data || IsBadReadPtr(data+0x88,8) || IsBadReadPtr(data+0x106,2)) return false;
    const float maximum=*reinterpret_cast<const float*>(data+0x88),current=*reinterpret_cast<const float*>(data+0x8c);
    if(!std::isfinite(maximum) || maximum<=0.f || !std::isfinite(current)) return false;
    sample={current,maximum,reinterpret_cast<RepairStatus>(RepairAddress(0x100646f0))(data)};
    return true;
}
static bool RepairFullyHealthy(const void* health) {
    const auto* data=static_cast<const uint8_t*>(health);
    if(!data || IsBadReadPtr(data+0x88,8)) return false;
    const float maximum=*reinterpret_cast<const float*>(data+0x88),current=*reinterpret_cast<const float*>(data+0x8c);
    return std::isfinite(maximum) && maximum>0.f && std::isfinite(current) && current>=maximum;
}
static bool RepairHealthDamaged(void* health) {
    auto* data=static_cast<uint8_t*>(health);
    if(!data || IsBadReadPtr(data+0x88,8)) return false;
    const float maximum=*reinterpret_cast<const float*>(data+0x88),current=*reinterpret_cast<const float*>(data+0x8c);
    const int status=reinterpret_cast<RepairStatus>(RepairAddress(0x100646f0))(health);
    return repair::NeedsRepair(current,maximum,status);
}
static repair::Offer ClassifyRepairOffer(uint8_t* entity) {
    return repair::ClassifyOffer(ReadRepairModel(entity).profile,[entity] {
        auto* health=RepairHealth(entity);
        return !RepairFullyHealthy(health) && RepairHealthDamaged(health);
    });
}
static bool RepairOfferAllowed(const void* monitor,const void* candidate,const void* usage) {
    if(!VehicleRepairRequested() || !candidate || !usage || IsBadReadPtr(candidate,4) || IsBadReadPtr(usage,0x1c)) return true;
    const auto* text=static_cast<const uint8_t*>(usage);
    // Native small string used by the vehicle's repair response. Enter/exit
    // and other vehicle usage names share this monitor and stay native.
    const auto capacity=*reinterpret_cast<const uint32_t*>(text+0x18);
    if(*reinterpret_cast<const uint32_t*>(text+0x14)!=7 || capacity<7) return true;
    const auto* name=capacity<16?text+4:*reinterpret_cast<const uint8_t* const*>(text+4);
    if(!name || IsBadReadPtr(name,8) || std::memcmp(name,"ratchet",8)) return true;
    auto* handle=*static_cast<Handle* const*>(candidate);
    if(!handle || IsBadReadPtr(handle,sizeof *handle)) return true;
    const auto id=RepairId(handle);
    if(!id || id==fc2vr::mission_hatch::Trigger) return true;
    const auto* self=static_cast<const uint8_t*>(monitor);
    if(!self || !g_playerEntR || IsBadReadPtr(self+0x10,4)) return true;
    const auto* owner=*reinterpret_cast<const uint8_t* const*>(self+0x10);
    const auto* player=owner && !IsBadReadPtr(owner+8,4)?*reinterpret_cast<Handle* const*>(owner+8):nullptr;
    if(!player || IsBadReadPtr(player,sizeof *player) || player->ent!=g_playerEntR) return true;
    const auto offer=ClassifyRepairOffer(handle->ent);
    if(offer==repair::Offer::Native) return true;
    if(offer==repair::Offer::Manual) {
        AcquireSRWLockExclusive(&g_repairVisualLock);
        g_repairOffer=id;g_repairOfferAt=GetTickCount64();g_repairOfferEpoch=g_loadingEpoch.load();
        ReleaseSRWLockExclusive(&g_repairVisualLock);
        return !VehicleRepairOwnsHands() || id!=g_repair.target;
    }
    static unsigned rejected=0;
    if(rejected++<6) LOG("vehicle repair: dismissed healthy vehicle ratchet offer");
    return false;
}
static uint64_t CurrentRepairOffer() {
    AcquireSRWLockShared(&g_repairVisualLock);
    const auto id=g_repairOfferEpoch==g_loadingEpoch.load() && GetTickCount64()-g_repairOfferAt<250?g_repairOffer:0;
    ReleaseSRWLockShared(&g_repairVisualLock);
    return id;
}
static bool PhysicalRepairGripNearHood() {
    return g_repairApproach.reach>0.f && g_repairNearby && g_repairNearby==CurrentRepairOffer();
}
static bool __fastcall CheckRepairPrompt(void* data,void* edx,void* pawn) {
    if(!g_nativeRepairPrompt(data,edx,pawn)) return false;
    if(!VehicleRepairRequested()) return true;
    // The original predicate resolved this same live entity before reading health.
    auto* owner=*reinterpret_cast<uint8_t**>(static_cast<uint8_t*>(data)+8);
    auto* handle=owner?*reinterpret_cast<Handle**>(owner+8):nullptr;
    if(!handle || !handle->ent) return true;
    return ClassifyRepairOffer(handle->ent)!=repair::Offer::Hidden;
}
static void InstallVehicleRepair(bool available,PatchFn patch,RepairPublish publisher) {
    // Validate each edition before installing the native repair predicate.
    constexpr uint8_t resolve[]{0x8b,0x01,0x23,0x41,0x04,0x56,0x83,0xf8,0xff,0x75,0x36,0x57};
    constexpr uint8_t eligible[]{0x8b,0x49,0x10,0xe9,0x28,0xee,0xff,0xff};
    constexpr uint8_t component[]{0x56,0x8b,0xf1,0xf7,0x46,0x70,0,0x10,0,0};
    constexpr uint8_t steps[]{0x8b,0x44,0x24,0x10,0xd9,0x44,0x24,0x0c};
    constexpr uint8_t damage[]{0xf3,0x0f,0x10,0x89,0x88,0,0,0,0x32,0xc0};
    constexpr uint8_t status[]{0x80,0xb9,0x07,0x01,0,0,0};
    constexpr uint8_t stringCtor[]{0x51,0x56,0x8b,0xf1,0x33,0xc0,0x57,0x8d,0x4c,0x24,0x0b,0x88,0x44,0x24,0x0b,0x89,0x46,0x14};
    constexpr uint8_t event[]{0x8b,0x44,0x24,0x04,0x56,0x6a,0x01,0x50,0x8b,0xf1};
    constexpr uint8_t eventDtor[]{0x51,0x56,0x8b,0xf1,0x83,0x7e,0x20,0x10};
    constexpr uint8_t graphicsDirty[]{0x8a,0x46,0x3c,0xa8,0x01,0x57,0x0f,0x84};
    constexpr uint8_t skeletonDirty[]{0x8a,0x86,0x10,0x01,0x00,0x00,0x80,0xa6,0x10,0x01,0x00,0x00,0xfe};
    constexpr uint8_t partCopy[]{0x0f,0x28,0x00,0x0f,0x29,0x41,0x40};
    constexpr uint8_t prompt[]{0x83,0xec,0x30,0x53,0x57,0x8b,0xf9};
    constexpr uint8_t promptHealthOwner[]{0x8b,0x57,0x08,0x55,0x56,0x8b,0x72,0x08,0x8b,0x6e,0x0c};
    constexpr uint8_t repairPool[]{0xf3,0x0f,0x59,0x44,0x24,0x04,0xf3,0x0f,0x58,0x81,0x8c,0x00,0x00,0x00};
    constexpr uint8_t simPublish[]{0x8b,0x4c,0x24,0x18,0xe8,0x55,0xc0,0xd7,0xff};
    constexpr uint8_t playCue[]{0x56,0x57,0x8b,0x7c,0x24,0x0c,0x83,0xff,0xff,0x8b,0xf1};
    constexpr uint8_t entityCue[]{0x53,0x8b,0x5c,0x24,0x08,0x3b,0x1d};
    constexpr uint8_t releaseCueOwner[]{0x83,0x46,0x08,0xff,0x75,0x10};
    const auto matches=[](uint32_t va,const auto& bytes) {
        return gameaddr::LocalMatch(g_base,va-0x10000000u,bytes,sizeof bytes);
    };
    const bool authored=LoadNativeHandPoses("fc2vr_native_repair_pose.bin",g_nativeRepairPoses)
        && g_nativeRepairPoses.Find(RepairPoseKey);
    const auto healthType=RepairAddress(0x10f2d948),healthDescriptor=RepairAddress(0x10f2d95c);
    g_vehicleHealthProbeReady=gameaddr::Verified() && matches(0x104d5530,component)
        && matches(0x100646f0,status) && healthType && healthDescriptor
        && !IsBadReadPtr(reinterpret_cast<const void*>(healthType),4)
        && !IsBadReadPtr(reinterpret_cast<const void*>(healthDescriptor),4);
    g_vehiclePartPublisher=publisher && gameaddr::Verified() && matches(0x104d5530,component)
        && matches(0x1050d310,graphicsDirty) && matches(0x1050d32c,skeletonDirty)
        && matches(0x1050afc9,partCopy) && matches(0x107912a2,simPublish) ? publisher : nullptr;
    const bool ready=available && g_vehiclePartPublisher && authored
        && matches(0x1009c630,resolve) && matches(0x100db970,eligible)
        && matches(0x1007d980,steps)
        && matches(0x10066a20,damage) && matches(0x100646f0,status)
        && matches(0x10003300,stringCtor)
        && matches(0x1004fa10,event) && matches(0x105d2740,eventDtor)
        && matches(0x100da5f0,prompt) && matches(0x100da61f,promptHealthOwner) && matches(0x10066a33,repairPool);
    const bool promptHook=ready && patch(RepairAddress(0x100da5f0),prompt,sizeof prompt,
        reinterpret_cast<void*>(&CheckRepairPrompt),reinterpret_cast<void**>(&g_nativeRepairPrompt));
    g_nativeRepairPublish=promptHook?publisher:nullptr;
    g_repairAudioInstalled=promptHook && g_pumpAudioInstalled && matches(0x106159e0,playCue)
        && matches(0x105182f0,entityCue) && matches(0x1051836b,releaseCueOwner);
    g_repairEnabled.store(promptHook && g_c.manualVehicleRepair);
    LOG("vehicle repair: on-foot vehicle rigs enabled=%d, authored ratchet pose=%d, stock audio=%d",promptHook,authored,g_repairAudioInstalled);
}

static void MaintainRepairAudio(bool withinReach) {
    if(g_repairAudioInstalled)
        g_repairAudio.Maintain(withinReach?1:0,GetTickCount64(),PumpAudioAcquire,PumpAudioRelease,PumpAudioPlaying);
}
static bool PlayRepairCue(RepairCue cue,Handle* car) {
    const auto index=static_cast<unsigned>(cue);
    if(!g_repairAudioInstalled || !g_repairAudio.ReadyFor(1,index,1,PumpAudioResourceReady)) return false;
    uint32_t manager=0,vtable=0,play=0;
    if(!PumpAudioRead(g_base+g_pumpAudioProfile.manager,&manager,4) || !manager
        || !PumpAudioRead(manager,&vtable,4) || vtable!=g_base+g_pumpAudioProfile.managerVtable
        || !PumpAudioRead(vtable+0x9c,&play,4) || play!=RepairAddress(0x106159e0)) return false;
    const auto id=RepairSoundPackages[index];
    const int soundType=index<2?13:14;
    uint32_t voice=UINT32_MAX;
    if(car && car->ent) {
        // Stock entity audio consumes one handle reference, including failures.
        using PlayEntity=uint32_t (__cdecl *)(uint32_t,int,Handle*);
        ++car->ref;
        voice=reinterpret_cast<PlayEntity>(RepairAddress(0x105182f0))(id,soundType,car);
    }
    if(!fc2vr::weapons::ValidPumpVoice(voice)) {
        using Play=uint32_t (__fastcall *)(void*,void*,uint32_t,int,void*,float);
        voice=reinterpret_cast<Play>(play)(reinterpret_cast<void*>(manager),nullptr,id,soundType,nullptr,0.f);
    }
    const bool tracked=g_repairAudio.Track(voice);
    static unsigned reports[4]{};
    if(reports[index]++<4) LOG("vehicle repair: sound cue %08x voice=%08x",id,voice);
    return tracked;
}

struct RepairTarget {
    uint64_t id;
    Handle* handle=nullptr;
    uint8_t* entity=nullptr;
    uint8_t* graphics=nullptr;
    void* vehicle=nullptr;
    Bone* bones=nullptr;
    int count=0;
    repair::Rig rig{};
    explicit RepairTarget(uint64_t key):id(key) {
        if(!key) return;
        reinterpret_cast<RepairResolve>(RepairAddress(0x1009c630))(&id,nullptr,&handle);
        if(RepairId(handle)!=id) return;
        entity=handle->ent;
    }
    ~RepairTarget() { HandleRelease(handle); }
    RepairTarget(const RepairTarget&)=delete;
    bool Bind() {
        // The entity has the same component types the original repair
        // request resolves. No occupant, actor-alignment or camera setup.
        if(!entity || !*reinterpret_cast<const uint32_t*>(RepairAddress(0x10f2f07c))
            || !*reinterpret_cast<const uint32_t*>(RepairAddress(0x10f2d948))) return false;
        vehicle=RepairComponent(entity,0x10f2f090);
        if(!vehicle) return false;
        const auto model=ReadRepairModel(entity);
        if(!model.profile) return false;
        graphics=model.graphics;bones=model.bones;count=model.count;
        const float* m=reinterpret_cast<const float*>(entity+0x30);
        const repair::Point right{m[0],m[1],m[2]},fore{m[4],m[5],m[6]},up{m[8],m[9],m[10]},p{m[12],m[13],m[14]};
        const auto unit=[](repair::Point v) { return std::fabs(repair::Dot(v,v)-1.f)<.10f; };
        if(!unit(right) || !unit(fore) || !unit(up) || up.z<.65f || !std::isfinite(repair::Dot(p,p))) return false;
        const auto world=[&](repair::Point v) { return p+right*v.x+fore*v.y+up*v.z; };
        const auto hinge=model.profile->ExposedEngine()?model.profile->socket:
            RepairPoint(Read3(bones[model.profile->hinge].model+12));
        if(!std::isfinite(repair::Dot(hinge,hinge))) return false;
        rig={world(model.profile->socket),world(hinge),right,fore,up,true,model.profile};
        return true;
    }
    bool Eligible(void* pawn) const {
        return vehicle && RepairHealthDamaged(RepairHealth(entity))
            && reinterpret_cast<RepairEligible>(RepairAddress(0x100db970))(vehicle,pawn);
    }
    void Publish(float angle,float rest,const RepairVisual& visual={}) const {
        if(rig.profile->ExposedEngine()) PublishRepair(nullptr,0,0,visual,nullptr,rig.profile);
        else PublishRepair(bones,angle,rest,visual,graphics,rig.profile,count);
    }
};

// Only resolve on the player thread, after the native mission trigger
// has actually queried this player. Never retain its entity across frames.
static fc2vr::deck::Observation g_bargePose;
static void UpdateBargePose(uint8_t* player) {
    static fc2vr::deck::Watch watch;
    fc2vr::deck::Observation pose;
    const auto epoch=g_loadingEpoch.load();
    const auto tick=uint64_t(QpcSec()*1000);
    const bool eligible=player && !LoadingTransition() && !controls::VehicleMode();
    if(eligible) {
        RepairTarget hatch(fc2vr::mission_hatch::Trigger);
        if(hatch.entity && !IsBadReadPtr(hatch.entity+0x30,64) && !IsBadReadPtr(player+0x60,12))
            pose=fc2vr::deck::FromTrigger(reinterpret_cast<const float*>(hatch.entity+0x30),
                reinterpret_cast<const float*>(player+0x60),epoch,tick);
    }
    Lock();g_bargePose=pose;Unlock();
    if(!eligible || !watch.Continue(pose,epoch,tick)) {
        watch={};
        barge_hatch::watching.store(false);
    }
}
fc2vr::deck::Observation ReadBargePose() {
    if(!barge_hatch::watching.load() || !g_csInit || LoadingTransition()) return {};
    Lock();const auto pose=g_bargePose;Unlock();
    return pose.At(g_loadingEpoch.load(),uint64_t(QpcSec()*1000));
}

static bool TestSpawnPlacement(const fc2vr::weapon_test::TestSpawn& model,uint8_t* player,
    const float* feet,repair::Point forward,float (&position)[3]) {
    const float distance=model.halfLength+model.standOff;
    const repair::Point center{feet[0]+forward.x*distance,feet[1]+forward.y*distance,feet[2]};
    const repair::Point side{-forward.y,forward.x,0.f};
    const auto length=forward*model.halfLength,width=side*model.halfWidth;
    const repair::Point offsets[]{{},length+width,length-width,width-length,(length+width)*(-1.f)};
    const float down[]{0,0,-1};
    float ground=0;
    for(size_t i=0;i<std::size(offsets);++i) {
        const auto sample=center+offsets[i];
        const float from[]{sample.x,sample.y,sample.z+2.5f};
        float hit[3],normal[3];
        if(!GroundRayEx(from,down,4.f,hit,normal,nullptr,0x5BF,player)
            || !(normal[2]>.92f) || std::fabs(hit[2]-feet[2])>.85f) return false;
        if(!i) ground=hit[2];
        else if(std::fabs(hit[2]-ground)>.28f) return false;
    }
    const float height=model.clearanceHeight;
    const float check[]{center.x,center.y,ground+height*.5f};
    const auto radius=std::sqrt(model.halfLength*model.halfLength+model.halfWidth*model.halfWidth+height*height*.25f);
    Handle* hits[64];
    const int total=OverlapHandles(check,radius,hits,64,0xffffffffu);
    bool clear=total<64;
    for(int i=0;i<total;++i) {
        auto* entity=hits[i]->ent;
        float lo[3],hi[3];
        if(entity && entity!=player && PhysicsBounds(entity,lo,hi)
            && hi[2]>ground+.20f && lo[2]<ground+height) {
            const repair::Point delta{(lo[0]+hi[0])*.5f-center.x,(lo[1]+hi[1])*.5f-center.y,0};
            const float x=(hi[0]-lo[0])*.5f,y=(hi[1]-lo[1])*.5f;
            if(std::fabs(repair::Dot(delta,forward))<model.halfLength+x*std::fabs(forward.x)+y*std::fabs(forward.y)
                && std::fabs(repair::Dot(delta,side))<model.halfWidth+x*std::fabs(side.x)+y*std::fabs(side.y)) clear=false;
        }
        HandleRelease(hits[i]);
    }
    position[0]=center.x;position[1]=center.y;position[2]=ground+.18f;
    return clear;
}

static const char* SpawnTestEntity(const fc2vr::weapon_test::TestSpawn& model,uint8_t* pawn) {
    const bool pickup=&model==&fc2vr::weapon_test::CrossbowPickup;
    if(!gameaddr::Verified()) return "Test spawn requires a supported Far Cry 2 build";
    if(!pawn || controls::VehicleMode() || VehicleRepairOwnsHands()) return "Stand on foot before spawning";
    constexpr uint8_t spawn[]{0x56,0x8b,0x74,0x24,0x08,0x6a,0,0x83,0xca,0xff};
    constexpr uint8_t defaultTag[]{0xb8,0x01,0,0,0};
    constexpr uint8_t detachTransform[]{0x56,0x8b,0xf1,0x8b,0x86,0xc8,0,0,0,0x85,0xc0};
    constexpr uint8_t setPosition[]{0x6a,0,0x8d,0x44,0x24,0x08,0x50,0xe8,0x44,0xf5,0xff,0xff,0xc2,0x0c,0};
    constexpr uint8_t setRotation[]{0x6a,0,0x8d,0x44,0x24,0x08,0x50,0xe8,0xe4,0xf5,0xff,0xff,0xc2,0x0c,0};
    const auto matches=[](uint32_t va,const auto& bytes) {
        return gameaddr::LocalMatch(g_base,va-0x10000000u,bytes,sizeof bytes);
    };
    if(!matches(0x104dd270,spawn) || !matches(0x105732a0,defaultTag)
        || !matches(0x104cfd30,detachTransform) || !matches(0x104d2a40,setPosition) || !matches(0x104d2a50,setRotation))
        return "Spawn unavailable: native function validation failed";
    auto* manager=*reinterpret_cast<void**>(RepairAddress(0x11594270));
    if(!manager || !*reinterpret_cast<void**>(RepairAddress(0x11595228))) return "The game is still loading archetypes";
    auto* owner=*reinterpret_cast<Handle**>(pawn+8);
    auto* player=owner?owner->ent:nullptr;
    auto* body=PlayerCharComp(player);
    Frame f;
    Lock();f=g_frame;Unlock();
    float feet[3];
    if(!body || !CharGetPos(body,feet) || !std::isfinite(feet[1]) || !std::isfinite(feet[2])
        || !f.valid || !f.headValid || !f.headAuthority || !xr::HeadCurrent(f.source))
        return "Spawning needs a current headset pose in gameplay";
    auto forward=RepairPoint(f.gameplay.Direction(Read3(f.headF)));
    const float horizontal=std::hypot(forward.x,forward.y);
    if(!(horizontal>.5f)) return "Look ahead at clear, level ground";
    forward={forward.x/horizontal,forward.y/horizontal,0};
    float position[3];
    if(!TestSpawnPlacement(model,player,feet,forward,position)) return "Spawning needs clear, level ground ahead";

    // The stock Lua spawn path passes the archetype string by reference and
    // transfers one native handle reference to the caller. All names exceed SSO.
    struct ArchetypeName { uint32_t allocator; const char* data; uint32_t padding[3],length,capacity; };
    static_assert(sizeof(ArchetypeName)==0x1c);
    const auto size=static_cast<uint32_t>(std::strlen(model.archetype));
    const ArchetypeName name{0,model.archetype,{},size,size};
    uint32_t tag=0;
    reinterpret_cast<uint32_t* (__cdecl *)(uint32_t*)>(RepairAddress(0x105732a0))(&tag);
    Handle* handle=nullptr;
    using Spawn=Handle** (__thiscall *)(void*,Handle**,const ArchetypeName*,const uint32_t*);
    reinterpret_cast<Spawn>(RepairAddress(0x104dd270))(manager,&handle,&name,&tag);
    if(!handle || !handle->ent) {
        HandleRelease(handle);
        LOG("test menu: native library rejected %s (tag=%u)",model.archetype,tag);
        return pickup ? "Crossbow unavailable here (requires the DLC)" : "Vehicle unavailable in the current area";
    }
    using Set=void (__thiscall *)(void*,float,float,float);
    auto* entity=handle->ent;
    reinterpret_cast<void (__thiscall *)(void*)>(RepairAddress(0x104cfd30))(entity);
    reinterpret_cast<Set>(RepairAddress(0x104d2a40))(entity,position[0],position[1],position[2]);
    reinterpret_cast<Set>(RepairAddress(0x104d2a50))(entity,pickup?-.2288f:0.f,pickup?1.3380f:0.f,std::atan2(forward.x,-forward.y));
    float actual[3]{};
    EntPos(entity,actual);
    LOG("test menu: native spawn %s id=%llu target=(%.2f,%.2f,%.2f) actual=(%.2f,%.2f,%.2f)",model.archetype,
        static_cast<unsigned long long>(RepairId(handle)),position[0],position[1],position[2],actual[0],actual[1],actual[2]);
    HandleRelease(handle);
    return repair::Near(RepairPoint(Read3(actual)),RepairPoint(Read3(position)),.35f)?nullptr
        :"Entity created but its position could not be verified (see log)";
}

static float LimitRepairRoomStep(const float* feet,const float* direction,float step) {
    return g_repairApproach.LimitStep(RepairPoint(Read3(feet)),RepairPoint(Read3(direction)),step);
}
static uint64_t FindRepairVehicle(repair::Point feet,repair::Point facing) {
    uint64_t best=0;
    float distance=2.f;
    const auto consider=[&](uint64_t id) {
        if(!id || id==best || id==fc2vr::mission_hatch::Trigger) return;
        RepairTarget car(id);
        if(!car.entity || IsBadReadPtr(car.entity+0x60,12)
            || !repair::Near(RepairPoint(Read3(reinterpret_cast<const float*>(car.entity+0x60))),feet,5.f)
            || !car.Bind() || !RepairHealthDamaged(RepairHealth(car.entity))) return;
        const auto approach=repair::Approach::At(car.rig,feet,facing);
        if(!approach.valid) return;
        const auto delta=feet-approach.bumper;
        const float score=std::hypot(repair::Dot(delta,approach.outward),repair::Dot(delta,approach.right));
        if(score<distance) { best=id;distance=score; }
    };
    consider(CurrentRepairOffer());
    // Local physics ownership survives color variants and spawned instances.
    // Stock opening-route references cover the original car during streaming.
    const float center[]{feet.x+facing.x,feet.y+facing.y,feet.z+.75f};
    Handle* hits[64];
    const int total=OverlapHandles(center,3.2f,hits,64,0xffffffffu);
    for(int i=0;i<total;++i) {
        const auto id=RepairId(hits[i]);
        consider(id);
        HandleRelease(hits[i]);
    }
    for(auto id:repair::TutorialCars) consider(id);
    return best;
}
static void UpdateRepairApproach(uint8_t* player,const Frame& f) {
    g_repairApproach={};
    repair::Point desired{};
    float feet[3];
    auto* body=PlayerCharComp(player);
    if(!g_repair.hatch.valid && f.headValid && body && CharGetPos(body,feet) && g_repairModels.load()) {
        const auto head=RepairPoint(f.game.Position(Read3(f.headO)));
        const auto facing=RepairPoint(f.game.Direction(Read3(f.headF)));
        const auto position=RepairPoint(Read3(feet));
        const auto now=GetTickCount64();
        if(!g_repair.target && now>=g_nextRepairScan) {
            g_repairNearby=FindRepairVehicle(position,facing);
            g_nextRepairScan=now+160;
        }
        RepairTarget car(g_repair.target?g_repair.target:g_repairNearby);
        if(car.Bind()) {
            auto approach=repair::Approach::At(car.rig,position,facing);
            if(approach.valid && (g_repair.target || RepairHealthDamaged(RepairHealth(car.entity)))) {
                g_repairApproach=approach;
                if(approach.reach>0.f) {
                    const float p[]{head.x,head.y,head.z},in[]{-approach.outward.x,-approach.outward.y,0.f};
                    approach.reach=std::max(0.f,RoomScaleFree(p,in,0.f,approach.reach+.05f,player)-.05f);
                    desired=approach.outward*(-approach.reach);
                }
            }
        }
    }
    AcquireSRWLockExclusive(&g_repairVisualLock);
    g_repairReach={desired.x,desired.y,desired.z};g_repairReachAt=GetTickCount64();
    g_repairReachEpoch=g_loadingEpoch.load();
    ReleaseSRWLockExclusive(&g_repairVisualLock);
}

static void NotifyRepairComplete(uint8_t* player) {
    // The native event constructor copies a VC8 string object. Construct the
    // name with Dunia's allocator and keep it in the 15-byte inline buffer,
    // so the temporary owns no heap allocation.
    constexpr char text[] = "repair_complete";
    static_assert(sizeof text <= 16, "The repair event name must fit inline");
    struct alignas(4) NativeString { uint8_t storage[0x1c]; };
    NativeString name{};
    reinterpret_cast<NativeString* (__thiscall *)(NativeString*,const char*)>(RepairAddress(0x10003300))(&name,text);

    alignas(16) uint8_t event[0x40]{};
    reinterpret_cast<void* (__thiscall *)(void*,const NativeString*)>(RepairAddress(0x1004fa10))(event,&name);
    reinterpret_cast<void (__thiscall *)(void*,void*)>((*reinterpret_cast<void***>(player))[0x20/4])(player,event);
    reinterpret_cast<void (__thiscall *)(void*)>(RepairAddress(0x105d2740))(event);
}
static void AdvanceRepair(const RepairTarget& car,uint8_t* pawn,uint8_t* player) {
    if(!car.Eligible(pawn)) return;
    auto* data=*reinterpret_cast<uint8_t**>(static_cast<uint8_t*>(car.vehicle)+0x10);
    auto* health=RepairHealth(car.entity);
    if(!data || !health) return;
    constexpr uint32_t key=0x646a859d; // iRepairSteps
    const float authored=*reinterpret_cast<float*>(data+0x30);
    const float steps=reinterpret_cast<RepairSteps>(RepairAddress(0x1007d980))(pawn,data,&key,authored,0);
    if(!std::isfinite(steps) || steps<1.f || steps>100.f) return;
    const auto status=reinterpret_cast<RepairStatus>(RepairAddress(0x100646f0));
    const int old=status(health);
    reinterpret_cast<RepairDamage>(RepairAddress(0x10066a20))(health,1.f/steps);
    const int after=status(health);
    // The fan boat clears its damage class before the health pool is full.
    // The stock sequence tops it up on completion. Do this on the final hand stroke.
    if(car.rig.profile->ExposedEngine() && after==0 && !RepairFullyHealthy(health))
        reinterpret_cast<RepairDamage>(RepairAddress(0x10066a20))(health,1.f);
    const bool full=after==0 || RepairFullyHealthy(health);
    if(full) g_repair.action.Finish();
    PlayRepairCue(RepairCue::Drive,car.handle);
    LOG("vehicle repair: sideways stroke %u of %.1f, full=%d status=%d->%d",++g_repair.strokes,steps,full,old,after);
    if(full) {
        xr::Haptic(1,.8f,.18f);
        LOG("vehicle repair: ratchet locked, %s to withdraw",car.rig.profile->grilleSocket?"pull straight back":"lift");
    } else xr::Haptic(1,.45f,.045f);
    // The opening mission disables its car as soon as this event arrives
    // and re-enables it after the phone call. A resumed partial repair must
    // still notify the mission when the engine reaches its healthy state.
    if(repair::TutorialCar(car.id) ? full : old==3 && after!=3) {
        LOG("vehicle repair: dispatching completion for %llu at status %d",
            static_cast<unsigned long long>(car.id),after);
        NotifyRepairComplete(player);
        LOG("vehicle repair: completion returned");
    }
}

static bool TickVehicleRepair(uint8_t* pawn,uint8_t* player,const Frame& f,void* weapon) {
    const auto requested=TakeRequestedRepair(player);
    if(!VehicleRepairRequested()) {
        if(g_repair.target || g_repairApproach.valid) {
            RetireRepair(player);
            MaintainRepairAudio(false);
        }
        return false;
    }
    if(!player || controls::VehicleMode() || g_climbWas) {
        if(g_repair.target || g_repairApproach.valid) RetireRepair(player);
        MaintainRepairAudio(false);
        return false;
    }
    const bool context=controls::NormalControls()
        && !controls::PassiveRide() && !controls::MenuControls() && !controls::ItemControls()
        && !controls::MapOpen();
    if(!context) {
        g_repairApproach={};
        if(g_repair.target) {
            if(!g_repair.suspended) LOG("vehicle repair: paused for native controls");
            g_repair.action.Suspend();
            g_repair.suspended=true;
            g_repair.neutralRequired[0]=g_repair.neutralRequired[1]=true;
        }
        for(auto& intent:g_repairGrip) intent.Consume();
        g_repairHandsUntil=0;
        MaintainRepairAudio(false);
        return false;
    }
    UpdateRepairApproach(player,f);
    MaintainRepairAudio(g_repairApproach.valid || g_repair.target);
    const bool head=f.headValid && xr::HeadCurrent(f.source);
    const bool fresh=f.source.sequence!=g_repair.sample;
    const uint64_t now=GetTickCount64();
    repair::Hand hands[2];
    for(int h=0;h<2;++h) {
        auto& hand=hands[h];
        const float squeeze=h?f.rSqueeze:f.lSqueeze;
        const bool valid=head && (h?(f.handValid && !f.handSynth):(f.leftValid && !f.leftSynth))
            && xr::InputCurrent(f.source,h) && !g_held[h].active && !g_npc[h].on
            && !controls::PhysicalThrowClaimed(h);
        if(g_repair.neutralRequired[h] && valid && squeeze<=.35f) g_repair.neutralRequired[h]=false;
        if(valid && !g_repair.neutralRequired[h]) {
            hand=RepairHand(f,h);
            hand.position=hand.position+RepairPoint(f.repairReach);
            hand.valid=true;
        }
        hand.downGrip=hand.valid && squeeze>(g_gripPrev[h]?.35f:.60f);
        hand.grabIntent=g_repairGrip[h].Sample(hand.downGrip,fresh && !g_gripPrev[h],now);
    }
    if(!g_repair.target) {
        if(!g_repairModels.load() || !head
            || (!requested && (f.twoHand || (!hands[0].grabIntent && !hands[1].grabIntent)))) return false;
        if(requested || g_repairNearby) {
            RepairTarget car(requested?requested:g_repairNearby);
            if(requested==fc2vr::mission_hatch::Trigger) {
                if(!barge_hatch::manualGraph.load() || !car.entity || IsBadReadPtr(car.entity+0x30,64)) return false;
                const auto* m=reinterpret_cast<const float*>(car.entity+0x30);
                car.rig=repair::HatchRig(RepairPoint(Read3(m+12)),RepairPoint(Read3(m)),RepairPoint(Read3(m+4)),
                    RepairPoint(f.game.Position(Read3(f.headO))));
                if(!car.rig.valid) return false;
                g_repair.hatch=car.rig;
                g_repair.loadingEpoch=g_loadingEpoch.load();
            } else if(!car.Bind() || !car.Eligible(pawn)) return false;
            const bool exposed=car.rig.profile->ExposedEngine();
            if(!requested) {
                const auto atHood=[&](const repair::Hand& hand) {
                    return hand.grabIntent && repair::Repair::AtHood(car.rig,hand.position,0);
                };
                if(exposed || (!atHood(hands[0]) && !atHood(hands[1]))) return false;
            }
            if(exposed) {
                g_repair.action.TakeExposedTool();
                xr::Haptic(1,.3f,.035f);
                LOG("vehicle repair: %s repair started from Use",car.rig.profile->name);
            } else {
                const auto& hinge=car.bones[car.rig.profile->hinge];
                const float rest=std::atan2(hinge.model[6],hinge.model[5]);
                if(!std::isfinite(rest)) return false;
                g_repair.hoodRest=rest;
            }
            g_repair.target=car.id;
            g_repair.stamp=f.source;
            if(weapon && !g_climbHolstered) {
                g_repair.ownsHolster=true;
                HolsterLock(player,true);
            }
            controls::CancelPendingUse();
        }
    }
    if(!g_repair.target) return false;
    RepairTarget car(g_repair.target);
    if(!car.entity) {
        RetireRepair(player);
        return true;
    }
    g_repairHandsUntil=GetTickCount()+350;
    const bool hatch=g_repair.hatch.valid;
    if(hatch) {
        car.rig=g_repair.hatch;
        if(g_loadingEpoch.load()!=g_repair.loadingEpoch || !barge_hatch::manualGraph.load() ||
            (head && !repair::Near(RepairPoint(f.game.Position(Read3(f.headO))),car.rig.socket,2.15f))) {
            RetireRepair(player);
            return true;
        }
    } else if(!car.Bind()) {
        g_repair.action.Suspend();
        PublishRepair(nullptr,0);
        return true;
    }
    if(head && !repair::Near(RepairPoint(f.game.Position(Read3(f.headO))),car.rig.hinge,4.1f)) {
        RetireRepair(player);
        return true;
    }
    if(g_repair.suspended && weapon && !g_climbHolstered) {
        g_repair.ownsHolster=true;
        HolsterLock(player,true);
    }
    if(g_repair.ownsHolster) {
        HolsterKeepAway();
        controls::SetHandsAway(true);
    }
    if(!hatch && !g_repair.closingSince && !g_repair.action.Finished() && !RepairHealthDamaged(RepairHealth(car.entity))) {
        LOG("vehicle repair: target no longer damaged; closing repair session");
        g_repair.closingSince=now;
    }
    if(car.rig.profile->ExposedEngine() && g_repair.closingSince) {
        RetireRepair(player);return true;
    }
    if(g_repair.closingSince) {
        car.Publish(0,g_repair.hoodRest);
        const bool published=RepairHoodPublished(false);
        if(published || now-g_repair.closingSince>650) {
            if(published && g_repair.closingByHand)
                PlayRepairCue(RepairCue::HoodClose,car.handle);
            LOG("vehicle repair: closed hood confirmed=%d",published);
            RetireRepair(player);
        }
        return true;
    }
    if(!fc2vr::authority::SameContext(g_repair.stamp,f.source) || !head || g_repair.suspended) {
        if(!g_repair.suspended) LOG("vehicle repair: paused for tracking");
        g_repair.action.Suspend();
        g_repair.suspended=!head;
        for(int h=0;h<2;++h) {
            hands[h]={};
            g_repair.neutralRequired[h]=true;
            g_repairGrip[h].Consume();
        }
    }
    for(int h=0;h<2;++h) if(g_repair.stamp.handGeneration[h]!=f.source.handGeneration[h]) {
        hands[h]={};
        g_repair.neutralRequired[h]=true;
        g_repairGrip[h].Consume();
    }
    const float dt=fresh && f.source.receivedMs>g_repair.stamp.receivedMs
        ? std::min(.045f,float(f.source.receivedMs-g_repair.stamp.receivedMs)*.001f) : 0.f;
    g_repair.stamp=f.source;
    g_repair.sample=f.source.sequence;
    const auto update=fresh ? g_repair.action.Sample(car.rig,hands,dt,car.rig.profile->ExposedEngine() || RepairHoodPublished(true)) : repair::Update{};
    if(update.grabbed>=0) {
        g_repairGrip[update.grabbed].Consume();
        xr::Haptic(update.grabbed,.25f,.045f);
        LOG("vehicle repair: %s hood grab hand=%s angle=%.1f entity=%llu",car.rig.profile->name,update.grabbed?"right":"left",
            g_repair.action.HoodAngle()*57.2958f,static_cast<unsigned long long>(g_repair.target));
    }
    if(update.released) LOG("vehicle repair: hood grip released at %.1f degrees",g_repair.action.HoodAngle()*57.2958f);
    if(update.opened || update.closed) xr::Haptic(update.feedbackHand,.4f,.06f);
    if(update.seated || update.removed) xr::Haptic(1,.5f,.06f);
    if(update.opened) LOG("vehicle repair: hood fully opened by hand");
    if(update.seated) LOG("vehicle repair: %s ratchet seated at %s",car.rig.profile->name,
        hatch?"deck hatch":car.rig.profile->ExposedEngine()?"stern engine":car.rig.profile->grilleSocket?"front grille":"engine bay");
    if(update.removed) LOG("vehicle repair: withdrew ratchet");
    if(update.ratchetReturn) PlayRepairCue(RepairCue::Return,car.handle);
    if(update.stroke && hatch) {
        PlayRepairCue(RepairCue::Drive,car.handle);
        if(++g_repair.strokes==2) g_repair.action.Finish();
        xr::Haptic(1,g_repair.action.Finished()?.75f:.4f,.075f);
        LOG("vehicle repair: hatch stroke %u/2",g_repair.strokes);
    } else if(update.stroke) AdvanceRepair(car,pawn,player);
    if(hatch && update.removed && g_repair.action.Finished()) g_repair.withdrawnAt=now;
    if(g_repair.withdrawnAt) {
        // Only return Use to the same live, selected trigger. A player looking
        // away while pulling the tool out gets a moment to look back.
        Lock();const auto offer=g_gripTarget;Unlock();
        const bool selected=head && offer.player==player && offer.manualRepair &&
            offer.id==car.id && GetTickCount64()-offer.tick<100;
        if(selected || now-g_repair.withdrawnAt>1800) {
            RetireRepair(player);
            if(selected && g_useCallback) {
                g_useRequest=true;
                g_useCallback();
            }
            LOG("vehicle repair: hatch returned to mission=%d",int(selected));
            return true;
        }
    } else if(car.rig.profile->ExposedEngine() && update.removed && g_repair.action.Finished()) {
        RetireRepair(player);return true;
    }
    if(!g_repair.action.Active()) {
        if(!update.closed) return true; // Use accepted: wait for the player to lift the hood.
        LOG("vehicle repair: hood closed by hand");
        g_repair.closingSince=now;
        g_repair.closingByHand=update.closed || g_repair.openingSound;
        car.Publish(0,g_repair.hoodRest);
    } else {
        const auto& action=g_repair.action;
        const auto ringRight=car.rig.right*(car.rig.profile->grilleSocket?.70f:1.f);
        car.Publish(action.HoodAngle(),g_repair.hoodRest,{action.Pose(),car.rig.socket,ringRight,car.rig.SocketNormal(),
            action.ToolOut() && !weapon && (head || action.Seated()),action.Seated(),action.Finished(),action.HoldingSocket(),
            hatch?car.rig.socket-car.rig.hinge:repair::Point{}});
        if(!g_repair.openingSound && action.HoodAngle()>.045f && RepairHoodPublished(false)) {
            if(!g_repair.openingSoundUntil) g_repair.openingSoundUntil=now+250;
            if(now<=g_repair.openingSoundUntil)
                g_repair.openingSound=PlayRepairCue(RepairCue::HoodOpen,car.handle);
        }
    }
    return true;
}
