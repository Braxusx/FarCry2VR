// Ithaca-only physical fore-end adapter. Included inside namespace arms after
// the validated attachment owner. Native ammunition and animation still run.
static SRWLOCK g_pumpLock=SRWLOCK_INIT;
static void PlayManualPumpCue(bool rear);
static void PumpCasingFeedback();
static volatile LONG g_pumpCasingSupported=0;
static volatile LONG g_pumpEnabled=1,g_pumpRequest=-1,g_pumpSupported=0;
struct PumpOwner {
    fc2vr::weapons::AttachmentOwner owner{};
    uint64_t identity=0,cycle=0,updated=0;
    bool pending=false,completed=false,releaseTrigger=true;
    int clipAfterShot=-1;
    float closedSpan=0;
    uint64_t casingCycle=0;
    fc2vr::weapons::CasingCycle casing;
    fc2vr::weapons::PumpStroke stroke;
    fc2vr::weapons::PumpOutput output;
};
static PumpOwner g_pumpOwners[8];
// Independent of gameplay state: changing options, loading or evicting a
// gesture cache must not silently discard a borrowed native model flag.
struct PumpSlide {fc2vr::weapons::AttachmentOwner owner{};fc2vr::weapons::PumpSlideLease lease;};
static PumpSlide g_pumpSlides[8];
static volatile LONG g_pumpSlideCount=0;
static void PumpRestoreSlideLeases(Bone* bones=nullptr,uint8_t* attachment=nullptr);
static uint64_t g_pumpIdentity=0;
static int g_pumpCurrent=-1;
static uintptr_t g_pumpPawn=0;
static bool g_pumpLoading=false;
static uintptr_t g_bulletFireVtable=0;
typedef void (__fastcall *BulletFire_t)(void*,void*,void*);
static BulletFire_t o_BulletFire=nullptr;
struct PumpCue {uint64_t identity=0,time=0;bool rear=false;};
static PumpCue g_pumpCues[4];
static unsigned g_pumpCueCount=0;
static void QueuePumpCue(uint64_t identity,uint64_t time,bool rear) {
    if(g_pumpCueCount==4) {
        for(unsigned i=1;i<4;++i) g_pumpCues[i-1]=g_pumpCues[i];
        --g_pumpCueCount;
    }
    g_pumpCues[g_pumpCueCount++]={identity,time,rear};
}

bool ManualPumpAvailable() {return g_pumpSupported!=0;}
bool ReadManualPump() {return g_pumpEnabled!=0;}
void QueueManualPump(bool enabled) {InterlockedExchange(&g_pumpRequest,enabled?1:0);}
void ManualPumpLoading(bool active) {
    AcquireSRWLockExclusive(&g_pumpLock);
    if(active && !g_pumpLoading) {
        for(auto& state:g_pumpOwners) state={};
        g_pumpCurrent=-1;g_pumpPawn=0;g_pumpCueCount=0;
    }
    g_pumpLoading=active;
    ReleaseSRWLockExclusive(&g_pumpLock);
}
static bool PumpRead(uintptr_t address,void* out,size_t size) {
    return fc2vr::diagnostics::CopyReadable(address,out,size)==size;
}
static bool PumpSlideNativeOwner(const fc2vr::weapons::AttachmentOwner& owner) {
    // Re-prove the native graph, even for a previously held rig. Never write
    // through a stale pointer merely because it is still readable or its
    // allocation resembles a shotgun. The verified weapon graphics embed
    // their skeleton at +E0, as in WorldBodyOcclusion's native identity guard.
    if(!fc2vr::weapons::SameAttachment(owner,owner) || owner.skeleton!=owner.graphics+0xE0) return false;
    uint32_t weaponHandle=0,graphicsHandle=0,weaponEntity=0,graphicsEntity=0;
    uint32_t attachment=0,parentHandle=0,parentEntity=0,bones=0;int count=0;
    return PumpRead(owner.weapon+8,&weaponHandle,4) && weaponHandle
        && PumpRead(weaponHandle+12,&weaponEntity,4) && weaponEntity==owner.entity
        && PumpRead(owner.graphics+8,&graphicsHandle,4) && graphicsHandle
        && PumpRead(graphicsHandle+12,&graphicsEntity,4) && graphicsEntity==owner.entity
        && PumpRead(owner.entity+0x78,&attachment,4) && attachment==owner.attachment
        && PumpRead(owner.attachment+0x18,&parentHandle,4) && parentHandle
        && PumpRead(parentHandle+12,&parentEntity,4) && parentEntity==owner.parent
        && PumpRead(owner.skeleton+0x20,&bones,4) && bones==owner.bones
        && PumpRead(owner.skeleton+0x2C,&count,4) && count==fc2vr::weapons::IthacaBoneCount;
}
static bool PumpSlideWritable(const fc2vr::weapons::AttachmentOwner& owner) {
    Bone check[fc2vr::weapons::IthacaBoneCount];
    return PumpSlideNativeOwner(owner) && PumpRead(owner.bones,check,sizeof check)
        && fc2vr::weapons::IsIthacaRig(check,fc2vr::weapons::IthacaBoneCount)
        && !IsBadWritePtr(reinterpret_cast<void*>(owner.bones),sizeof check)
        && !IsBadWritePtr(reinterpret_cast<void*>(owner.skeleton+0x30),1);
}
static void PumpPublishSlide(const fc2vr::weapons::AttachmentOwner& owner) {
    // Match native SetModel: hierarchy AND graphics skin-work scheduling test
    // this byte. A model/locked write alone leaves the old skinning cached.
    // Caller has just re-proved the graph and writability on the native owner.
    *reinterpret_cast<uint8_t*>(owner.skeleton+0x30)|=3;
}
static void PumpRestoreSlideLeases(Bone* bones,uint8_t* attachment) {
    if(!g_pumpSlideCount) return;
    AcquireSRWLockExclusive(&g_pumpLock);
    LONG count=0;
    for(auto& slide:g_pumpSlides) {
        if(slide.lease.Active() && (!bones || slide.owner.bones==reinterpret_cast<uintptr_t>(bones))
            && (!attachment || slide.owner.attachment==reinterpret_cast<uintptr_t>(attachment))) {
            if(!PumpSlideNativeOwner(slide.owner)) {
                // Native ownership/allocation changed. The old lease no longer
                // grants write authority, and must not migrate to the new owner.
                slide={};
            } else if(PumpSlideWritable(slide.owner)) {
                if(slide.lease.Restore(slide.owner,reinterpret_cast<Bone*>(slide.owner.bones),fc2vr::weapons::IthacaBoneCount))
                    PumpPublishSlide(slide.owner);
                if(!slide.lease.Active()) slide={};
            }
        }
        if(slide.lease.Active()) ++count;
    }
    InterlockedExchange(&g_pumpSlideCount,count);
    ReleaseSRWLockExclusive(&g_pumpLock);
}
// Called with g_pumpLock from native pose/publication only. A still-owned
// active lease is never evicted for a different rig. Destroyed/reassigned
// native graphs may be retired without touching their former bone storage.
static int FindPumpSlide(const fc2vr::weapons::AttachmentOwner& owner) {
    int empty=-1;
    for(int i=0;i<8;++i) {
        if(g_pumpSlides[i].lease.Active() && !PumpSlideNativeOwner(g_pumpSlides[i].owner)) g_pumpSlides[i]={};
        if(g_pumpSlides[i].lease.Active() && fc2vr::weapons::SameAttachment(g_pumpSlides[i].owner,owner)) return i;
        if(!g_pumpSlides[i].lease.Active() && empty<0) empty=i;
    }
    return empty;
}
static bool PumpOwnerCurrent(const fc2vr::weapons::AttachmentOwner& owner) {
    return owner.weapon==reinterpret_cast<uintptr_t>(g_curWeapon)
        && owner.parent==reinterpret_cast<uintptr_t>(g_playerEntR)
        && owner.skeleton==reinterpret_cast<uintptr_t>(g_wSkel)
        && owner.graphics==reinterpret_cast<uintptr_t>(g_wGfx)
        && g_typeKey==fc2vr::weapons::IthacaWeaponKey;
}
// Gameplay and the fore-end can use the live attached rig immediately.
struct PumpDraw {
    fc2vr::weapons::AttachmentOwner owner{};
    uint64_t published=0;
    float root[16]{},offset[16]{};
    bool haveHandBasis=false;
};
static PumpDraw g_firstPump;
static std::atomic<Bone*> g_firstPumpBones{nullptr};
// A first draw can go straight to ADS before the settled hand pose exists.
static PumpDraw FirstDrawPump(uint8_t* ent,uint8_t* attachment) {
    PumpDraw draw{};
    if(UnlimitedLoadedAmmo() || !g_pumpEnabled || !g_pumpSupported || g_typeKey!=fc2vr::weapons::IthacaWeaponKey
        || !ent || !attachment || !WeaponAttachmentAllowed() || IsBadReadPtr(attachment,0xc0))return draw;
    auto* sk=g_wSkel;
    if(!sk || IsBadReadPtr(sk+0x20,16) || *(int*)(sk+0x2c)!=fc2vr::weapons::IthacaBoneCount)return draw;
    auto* bones=*(Bone**)(sk+0x20);
    fc2vr::weapons::AttachmentOwner owner{uintptr_t(g_curWeapon),uintptr_t(ent),uintptr_t(attachment),
        uintptr_t(g_playerEntR),uintptr_t(g_wGfx),uintptr_t(sk),uintptr_t(bones),g_slot[12],g_slot[0],uintptr_t(g_playerSkel)};
    const int bone=*(int*)(attachment+0x1c);
    if((bone!=owner.hand && bone!=owner.camera) || !PumpSlideNativeOwner(owner)
        || IsBadReadPtr(bones,fc2vr::weapons::IthacaBoneCount*sizeof(Bone))
        || !fc2vr::weapons::IsIthacaRig(bones,fc2vr::weapons::IthacaBoneCount))return draw;
    draw.owner=owner;draw.published=GetTickCount64();
    if(bone==owner.hand) {
        memcpy(draw.root,bones[0].model,sizeof draw.root);
        memcpy(draw.offset,attachment+0x80,sizeof draw.offset);
        draw.haveHandBasis=true;
    }
    return draw;
}
static bool PumpOwnerSnapshot(fc2vr::weapons::AttachmentOwner& owner,uint64_t now) {
    uint64_t published=0;int count=0;
    AcquireSRWLockShared(&g_attachmentRestLock);
    owner=g_attachmentRest.owner;published=g_attachmentRest.published;count=g_attachmentRest.count;
    if(!count && g_firstPump.published) {
        owner=g_firstPump.owner;published=g_firstPump.published;count=fc2vr::weapons::IthacaBoneCount;
    }
    ReleaseSRWLockShared(&g_attachmentRestLock);
    if(UnlimitedLoadedAmmo() || !g_pumpSupported || !g_pumpEnabled || !WeaponPresentationAllowed() || !PumpOwnerCurrent(owner)
        || !fc2vr::weapons::SameAttachment(owner,owner) || now<published || now-published>250
        || count!=fc2vr::weapons::IthacaBoneCount) return false;
    Bone bones[fc2vr::weapons::IthacaBoneCount]{};
    return PumpRead(owner.bones,bones,sizeof bones) && fc2vr::weapons::IsIthacaRig(bones,count)
        && PumpOwnerCurrent(owner);
}
// Called with g_pumpLock. Identity is stable across holstering the same rig;
// reused pointers belonging to a different parent/attachment get another slot.
static int FindPumpOwner(const fc2vr::weapons::AttachmentOwner& owner,bool create) {
    int oldest=0;
    for(int i=0;i<8;++i) {
        if(fc2vr::weapons::SameAttachment(g_pumpOwners[i].owner,owner)) return i;
        if(g_pumpOwners[i].updated<g_pumpOwners[oldest].updated) oldest=i;
    }
    if(!create) return -1;
    auto& state=g_pumpOwners[oldest];state={};state.owner=owner;state.identity=++g_pumpIdentity;
    return oldest;
}
static void PumpSubmitFrame(const Frame& frame) {
    const LONG requested=InterlockedExchange(&g_pumpRequest,-1);
    if(requested>=0) {
        AcquireSRWLockExclusive(&g_pumpLock);
        if(requested!=g_pumpEnabled) {
            for(auto& state:g_pumpOwners) state={};
            g_pumpCurrent=-1;g_pumpCueCount=0;InterlockedExchange(&g_pumpEnabled,requested);
        }
        ReleaseSRWLockExclusive(&g_pumpLock);
    }
    const auto now=GetTickCount64();fc2vr::weapons::AttachmentOwner owner;
    const bool owned=PumpOwnerSnapshot(owner,now) && frame.weapon==reinterpret_cast<void*>(owner.weapon);
    const bool allowed=owned && frame.valid && frame.handValid && frame.leftValid
        && !frame.handSynth && !frame.leftSynth && !frame.map && !frame.phone
        && std::isfinite(frame.worldScale) && frame.worldScale>.01f && !ReloadActive();
    const auto current=xr::CurrentInputStamp();
    bool rear=false,front=false;
    AcquireSRWLockExclusive(&g_pumpLock);
    const auto pawn=reinterpret_cast<uintptr_t>(g_pawn);
    if(pawn && pawn!=g_pumpPawn) {
        for(auto& state:g_pumpOwners) state={};
        g_pumpCurrent=-1;g_pumpPawn=pawn;g_pumpCueCount=0;
    }
    const int index=owned && !g_pumpLoading?FindPumpOwner(owner,true):-1;
    // Invalidate the previous gesture on a weapon/context transition, while
    // retaining that weapon's outstanding cycle. Coming back requires regrip.
    if(g_pumpCurrent>=0 && g_pumpCurrent!=index) {
        auto& previous=g_pumpOwners[g_pumpCurrent];
        previous.output=previous.stroke.Update({});
        previous.casing.Reset();previous.casingCycle=0;
    }
    g_pumpCurrent=index;
    if(index>=0) {
        auto& state=g_pumpOwners[index];state.updated=now;
        if(!allowed) {state.casing.Reset();state.casingCycle=0;}
        // The support hand steers the rifle, so its axis rotates independently
        // of the main controller's wrist. Measure shortening of that steered
        // span, not projection onto an obsolete main-wrist axis. Turning the
        // gun with constant hand spacing must neither pump nor cancel a stroke.
        float span=0;
        const bool spanValid=allowed && fc2vr::weapons::PumpHandSpan(frame.gripO,frame.lgripO,frame.worldScale,span);
        const float pull=state.closedSpan-span;
        fc2vr::weapons::PumpSample sample;
        sample.owner=state.identity;sample.cycle=state.pending?state.cycle:0;sample.nowMs=now;
        sample.source=frame.source;sample.current=current;
        sample.enabled=g_pumpEnabled!=0;sample.allowed=allowed && spanValid;
        sample.leftTracked=frame.pumpTracked[0];sample.rightTracked=frame.pumpTracked[1];
        sample.grip=frame.twoHand && frame.lSqueeze>.35f;
        sample.pullbackMeters=pull;
        // A released grip need not remain near the fore-end. Re-capture from
        // the current fraction on its next valid grip, never jump it closed.
        if(!sample.grip || !state.output.gripping) sample.pullbackMeters=state.output.fraction*fc2vr::weapons::kPumpTravel,sample.lateralMeters=0;
        state.output=state.stroke.Update(sample);
        if(state.output.captureReference)
            state.closedSpan=span+state.output.fraction*fc2vr::weapons::kPumpTravel;
        rear=state.output.reachedRear;
        front=state.output.returnedFront;
        if(rear) QueuePumpCue(state.identity,now,true);
        if(rear) state.casing.Rear(state.identity,state.casingCycle);
        if(front) QueuePumpCue(state.identity,now,false);
        if(state.output.completed && state.pending) {
            state.pending=false;state.completed=true;state.releaseTrigger=true;
        }
    }
    ReleaseSRWLockExclusive(&g_pumpLock);
    if(rear || front) DLOG("Ithaca pump: rear=%d closed=%d",rear,front);
    if(rear) xr::Haptic(0,.3f,.025f);
    if(front) xr::Haptic(0,.5f,.035f);
}
static bool PumpFrameMode(const Frame& frame) {
    if(UnlimitedLoadedAmmo() || !g_pumpEnabled || !g_pumpSupported || !WeaponPresentationAllowed() || ReloadActive()) return false;
    const auto now=GetTickCount64();bool result=false;
    AcquireSRWLockShared(&g_pumpLock);
    if(g_pumpCurrent>=0) {
        const auto& state=g_pumpOwners[g_pumpCurrent];
        result=PumpOwnerCurrent(state.owner) && frame.weapon==reinterpret_cast<void*>(state.owner.weapon)
            && now>=state.updated && now-state.updated<=250;
    }
    ReleaseSRWLockShared(&g_pumpLock);return result;
}
static bool ManualPumpAudioActive() {
    if(UnlimitedLoadedAmmo() || !g_pumpEnabled || !g_pumpSupported || !WeaponPresentationAllowed() || ReloadActive()) return false;
    const auto now=GetTickCount64();bool active=false;
    AcquireSRWLockShared(&g_pumpLock);
    if(!g_pumpLoading && g_pumpCurrent>=0) {
        const auto& state=g_pumpOwners[g_pumpCurrent];
        active=PumpOwnerCurrent(state.owner) && now>=state.updated && now-state.updated<=250;
    }
    ReleaseSRWLockShared(&g_pumpLock);return active;
}
static void PumpFeedback() {
    // Casing delivery must not wait for an audio package to finish loading.
    PumpCasingFeedback();
    // Native sound manager calls stay on the gameplay thread. The queue owns
    // no engine object; feedback expires and cannot migrate to another weapon.
    const auto now=GetTickCount64();
    uint64_t audioOwner=0;
    if(ManualPumpAudioActive()) {
        AcquireSRWLockShared(&g_pumpLock);
        if(g_pumpCurrent>=0 && !g_pumpLoading) audioOwner=g_pumpOwners[g_pumpCurrent].identity;
        ReleaseSRWLockShared(&g_pumpLock);
    }
    MaintainPumpAudio(audioOwner,now);
    for(unsigned count=0;count<4;++count) {
        PumpCue cue;bool valid=false;
        AcquireSRWLockShared(&g_pumpLock);
        if(g_pumpCueCount) {
            cue=g_pumpCues[0];
            if(!g_pumpLoading && g_pumpCurrent>=0) {
                const auto& state=g_pumpOwners[g_pumpCurrent];
                valid=state.identity==cue.identity && PumpOwnerCurrent(state.owner)
                    && now>=cue.time && now-cue.time<=750;
            }
        }
        ReleaseSRWLockShared(&g_pumpLock);
        if(!cue.identity) break;
        valid=valid && ManualPumpAudioActive();
        // Packages load asynchronously. Retain an initial edge briefly while
        // loading, rather than playing an unregistered leaf and losing it.
        // Native readiness/resource calls never execute under the pump lock.
        if(valid && !PumpAudioReady(cue.identity,cue.rear)) break;
        bool consumed=false;
        AcquireSRWLockExclusive(&g_pumpLock);
        if(g_pumpCueCount && g_pumpCues[0].identity==cue.identity && g_pumpCues[0].time==cue.time
            && g_pumpCues[0].rear==cue.rear) {
            for(unsigned i=1;i<g_pumpCueCount;++i) g_pumpCues[i-1]=g_pumpCues[i];
            --g_pumpCueCount;consumed=true;
            valid=valid && !g_pumpLoading && g_pumpCurrent>=0
                && g_pumpOwners[g_pumpCurrent].identity==cue.identity
                && PumpOwnerCurrent(g_pumpOwners[g_pumpCurrent].owner);
        }
        ReleaseSRWLockExclusive(&g_pumpLock);
        if(consumed && valid && ManualPumpAudioActive()) PlayManualPumpCue(cue.rear);
    }
}
static bool PumpHandTravel(const Frame& frame,float* travel) {
    // Follow the same root-local SLIDE movement as the weapon model. The
    // attachment offset maps it to the main wrist; no free-hand calibration
    // or controller wrist rotation belongs in a held fore-end grasp.
    if(!PumpFrameMode(frame)) return false;
    bool result=false;
    AcquireSRWLockShared(&g_attachmentRestLock);
    AcquireSRWLockShared(&g_pumpLock);
    if(g_pumpCurrent>=0) {
        const auto& state=g_pumpOwners[g_pumpCurrent];
        if(PumpOwnerCurrent(state.owner) && frame.weapon==reinterpret_cast<void*>(state.owner.weapon)) {
            if(fc2vr::weapons::SameAttachment(state.owner,g_attachmentRest.owner))
                result=fc2vr::weapons::IthacaSlideHandTravel(g_attachmentRest.bones[0],g_attachmentRest.offset,state.output.fraction,travel);
            else if(g_firstPump.haveHandBasis && fc2vr::weapons::SameAttachment(state.owner,g_firstPump.owner))
                result=fc2vr::weapons::IthacaSlideHandTravel(g_firstPump.root,g_firstPump.offset,state.output.fraction,travel);
        }
    }
    ReleaseSRWLockShared(&g_pumpLock);
    ReleaseSRWLockShared(&g_attachmentRestLock);return result;
}
uint8_t FilterManualPumpTrigger(uint8_t trigger,bool trackedRelease) {
    if(UnlimitedLoadedAmmo() || !g_pumpEnabled || !g_pumpSupported || !WeaponPresentationAllowed()) return trigger;
    AcquireSRWLockExclusive(&g_pumpLock);
    if(!g_pumpLoading) for(auto& state:g_pumpOwners) {
        if(state.identity && PumpOwnerCurrent(state.owner)) {
            if(trackedRelease) state.releaseTrigger=false;
            if(state.pending || state.releaseTrigger) trigger=0;
        }
    }
    ReleaseSRWLockExclusive(&g_pumpLock);return trigger;
}
// Hand off a finished stroke once, even if the gameplay tick was paused
// during its final tracking sample. An empty partial reload uses this same
// stroke without starting a spent-casing event.
static bool UpdateShotgunChamber(uintptr_t weapon,uintptr_t bones,bool needsPump) {
    bool completed=false;
    AcquireSRWLockExclusive(&g_pumpLock);
    if(!UnlimitedLoadedAmmo() && !g_pumpLoading && g_pumpEnabled) for(auto& state:g_pumpOwners) {
        if(state.owner.weapon!=weapon || state.owner.bones!=bones || !PumpOwnerCurrent(state.owner))continue;
        completed=state.completed;
        state.completed=false;
        if(!completed && needsPump && !state.pending) {
            state.pending=true;state.releaseTrigger=true;++state.cycle;
        }
        break;
    }
    ReleaseSRWLockExclusive(&g_pumpLock);
    return completed;
}
static void PumpReloaded() {
    if(ManualShotgunReloadActive()||ShotgunOwnsReload(nullptr))return; // Shell insertion never chambers or clears a pending physical pump.
    // HUD counters are not owner-specific. Verify the native clip against the
    // clip retained after this exact weapon's shot before cancelling its gate.
    const uintptr_t weapon=reinterpret_cast<uintptr_t>(g_curWeapon);
    uint32_t controller=0;int clip=-1;
    if(!fc2vr::weapons::ReadFireField(weapon,0x24,controller,PumpRead)
        || !fc2vr::weapons::ReadFireField(controller,0x20,clip,PumpRead)) return;
    AcquireSRWLockExclusive(&g_pumpLock);
    for(auto& state:g_pumpOwners) if(PumpOwnerCurrent(state.owner) && state.pending
        && state.clipAfterShot>=0 && clip>state.clipAfterShot) {
        state.pending=state.completed=false;state.releaseTrigger=true;state.stroke.Clear();state.output={};
        state.casing.Reset();state.casingCycle=0;
    }
    ReleaseSRWLockExclusive(&g_pumpLock);
}
static fc2vr::weapons::FireContext CurrentPumpFireContext() {
    fc2vr::weapons::AttachmentOwner owner;fc2vr::weapons::FireContext result;
    const auto now=GetTickCount64();
    if(!PumpOwnerSnapshot(owner,now)) return result;
    AcquireSRWLockExclusive(&g_pumpLock);
    if(!g_pumpLoading && g_pumpPawn==reinterpret_cast<uintptr_t>(g_pawn) && PumpOwnerCurrent(owner)) {
        const int index=FindPumpOwner(owner,true);
        result={g_pumpPawn,owner.weapon,owner.bones,g_pumpOwners[index].identity,true,true};
    }
    ReleaseSRWLockExclusive(&g_pumpLock);return result;
}
static void __fastcall Hook_BulletFire(void* strategy,void* edx,void* pawn) {
    if(!manual_pistol::BeforeFire(strategy,pawn)||!manual_shotgun::BeforeFire(strategy,pawn))return;
    int pistolBefore=-1;uint32_t pw=0,pc=0;
    if(PumpRead((uintptr_t)strategy+0x40,&pw,4)&&PumpRead(pw+0x24,&pc,4))PumpRead(pc+0x20,&pistolBefore,4);
    if(g_pumpCasingSupported)manual_pistol::BeginBoltCasing(strategy,pawn,pistolBefore);
    // A native casing event can occur inside Fire or later in its animation.
    // Stage only a proven eligible local attempt; the authoritative ammo delta
    // below confirms it. Never replay a provisional dry/failed shot's effect.
    const auto casingOwner=CurrentPumpFireContext();
    fc2vr::weapons::FireSnapshot casingBefore;
    uint64_t casingCycle=0;
    if(g_pumpCasingSupported && fc2vr::weapons::ReadFireSnapshot(reinterpret_cast<uintptr_t>(strategy),
        reinterpret_cast<uintptr_t>(pawn),g_bulletFireVtable,casingOwner,PumpRead,casingBefore)
        && casingBefore.clip>0 && casingBefore.jam==0) {
        AcquireSRWLockExclusive(&g_pumpLock);
        for(auto& state:g_pumpOwners) if(state.identity==casingOwner.generation && !state.pending && PumpOwnerCurrent(state.owner)) {
            casingCycle=state.casingCycle=state.cycle+1;
            state.casing.BeginShot(state.identity,casingCycle);
        }
        ReleaseSRWLockExclusive(&g_pumpLock);
    }
    fc2vr::weapons::ObserveBulletFire(reinterpret_cast<uintptr_t>(strategy),reinterpret_cast<uintptr_t>(pawn),
        g_bulletFireVtable,PumpRead,CurrentPumpFireContext,[=]{
            o_BulletFire(strategy,edx,pawn);
            int clip=-1;
            if(pawn && pawn==g_pawn && pw==(uintptr_t)g_curWeapon && pistolBefore>0
                && fc2vr::weapons::ReadFireField(pc,0x20,clip,PumpRead) && clip==pistolBefore-1) {
                uint32_t properties=0;int pellets=1;
                fc2vr::weapons::ReadBulletPattern((uintptr_t)strategy,properties,pellets,PumpRead);
                RecordWeaponRecoil(pw,pawn,"bullet",pellets);
            }
            manual_pistol::AfterFire(strategy,pawn,pistolBefore);
            manual_shotgun::AfterFire(strategy,pawn,pistolBefore);
            special_reload::AfterFire(pw,pc,pawn,pistolBefore);
        },
        [](const fc2vr::weapons::FireContext& context) {
            uint32_t controller=0;int clip=-1;
            fc2vr::weapons::ReadFireField(context.weapon,0x24,controller,PumpRead);
            fc2vr::weapons::ReadFireField(controller,0x20,clip,PumpRead);
            AcquireSRWLockExclusive(&g_pumpLock);
            for(auto& state:g_pumpOwners) if(state.identity==context.generation && PumpOwnerCurrent(state.owner)) {
                state.pending=true;state.completed=false;state.releaseTrigger=true;state.clipAfterShot=clip;++state.cycle;
                state.casing.ConfirmShot(state.identity,state.cycle);
                DLOG("Ithaca pump: native shot clip=%d",clip);
            }
            ReleaseSRWLockExclusive(&g_pumpLock);
        });
    // Preserve the real shot delta until recoil, pump and casing observers have read it.
    if(pawn && pawn==g_pawn && pw && pw==(uintptr_t)g_curWeapon && pistolBefore>0)
        no_jam::RefillHeld();
    if(casingCycle) {
        AcquireSRWLockExclusive(&g_pumpLock);
        for(auto& state:g_pumpOwners) if(state.identity==casingOwner.generation)
            state.casing.CancelShot(state.identity,casingCycle);
        ReleaseSRWLockExclusive(&g_pumpLock);
    }
}
static bool DriveCurrentPumpSlide(const fc2vr::weapons::AttachmentOwner& saved,uint64_t published,const fc2vr::weapons::AttachmentOwner& current,
                                  uint64_t now,int bone,const float* offset,Bone* bones,int count) {
    if(UnlimitedLoadedAmmo() || !g_pumpEnabled || !g_pumpSupported || ReloadActive()) return false;
    float fraction=0;bool allowed=false,applied=false;
    AcquireSRWLockExclusive(&g_pumpLock);
    const int index=FindPumpOwner(current,false);
    if(index>=0) {
        const auto& state=g_pumpOwners[index];fraction=state.output.fraction;
        allowed=!g_pumpLoading && WeaponPresentationAllowed() && PumpOwnerCurrent(current)
            && now>=state.updated && now-state.updated<=250;
    }
    if(allowed && PumpSlideWritable(current)) {
        const int lease=FindPumpSlide(current);
        if(lease>=0) {
            auto& slide=g_pumpSlides[lease];
            if(slide.lease.Apply(saved,current,now,published,true,true,bone,offset,bones,count,fraction)) {
                slide.owner=current;
                PumpPublishSlide(current);
                applied=true;
                static unsigned strokes=0;
                if(fraction>.5f && strokes<4) {
                    ++strokes;
                    DLOG("Ithaca: native slide pose published (%.2f)",fraction);
                }
            }
        }
    }
    LONG active=0;for(const auto& slide:g_pumpSlides) if(slide.lease.Active()) ++active;
    InterlockedExchange(&g_pumpSlideCount,active);
    ReleaseSRWLockExclusive(&g_pumpLock);
    return applied;
}
static bool DriveCurrentPumpSlide(const AttachmentRest& saved,const fc2vr::weapons::AttachmentOwner& current,
                                  uint64_t now,int bone,const float* offset,Bone* bones,int count) {
    return DriveCurrentPumpSlide(saved.owner,saved.published,current,now,bone,offset,bones,count);
}
static void InstallManualPump(uintptr_t base,bool knownImage,bool attachment,PatchFn patch) {
    InterlockedExchange(&g_pumpEnabled,g_c.manualShotgunPump!=0);
    if(!knownImage || !attachment || !g_jamSupported || !g_c.weaponInHand) return;
    const auto profile=gameaddr::Detect()==gameaddr::GOG?fc2vr::weapons::BulletFireGog:fc2vr::weapons::BulletFireSteam;
    g_bulletFireVtable=base+profile.vtableRva;uint32_t function=0;
    const bool matches=PumpRead(g_bulletFireVtable+0x20,&function,sizeof function) && function==base+profile.functionRva;
    const bool installed=matches && patch(base+profile.functionRva,fc2vr::weapons::BulletFirePrologue,
        sizeof fc2vr::weapons::BulletFirePrologue,(void*)&Hook_BulletFire,(void**)&o_BulletFire);
    InterlockedExchange(&g_pumpSupported,installed);
    LOG("weapon-139: Ithaca physical pump observer=%d, manual=%d",installed,g_pumpEnabled);
}
