// Native casing particle only. This cdecl borrows all arguments and creates
// its own entity-handle references. Deferred state contains values, no native
// event, string-buffer, pawn or resource pointer to dereference later.
using PumpCasingSpawn_t=void (__cdecl *)(void*,const void*,const void*,const float*,const float*,const void*,const void*);
static PumpCasingSpawn_t o_PumpCasingSpawn=nullptr;
static bool PumpCasingOwner(fc2vr::weapons::AttachmentOwner& owner) {
    if(!g_pumpCasingSupported || ReloadActive() || !PumpOwnerSnapshot(owner,GetTickCount64())) return false;
    bool jammed=false;
    return fc2vr::weapons::ReadJamState(owner.weapon,PumpRead,jammed) && !jammed;
}
static void __cdecl Hook_PumpCasingSpawn(void* pawn,const void* particle,const void* bone,
    const float* position,const float* rotation,const void* eventName,const void* part) {
    fc2vr::weapons::AttachmentOwner owner;
    fc2vr::weapons::CasingDescriptor descriptor;
    const fc2vr::weapons::CasingArguments args{reinterpret_cast<uintptr_t>(pawn),
        reinterpret_cast<uintptr_t>(particle),reinterpret_cast<uintptr_t>(bone),
        reinterpret_cast<uintptr_t>(position),reinterpret_cast<uintptr_t>(rotation),
        reinterpret_cast<uintptr_t>(eventName),reinterpret_cast<uintptr_t>(part)};
    manual_pistol::Owner rifle;
    if(pawn && pawn==g_pawn && manual_pistol::Mode() && manual_pistol::Inspect(rifle) && rifle.key==M1903Key
        && fc2vr::weapons::CaptureCasing(args,PumpRead,descriptor,fc2vr::weapons::CasingKind::M1903)
        && manual_pistol::CaptureBoltCasing(rifle,descriptor))return;
    bool handled=false;
    if(pawn && pawn==g_pawn && fc2vr::weapons::CaptureIthacaCasing(args,PumpRead,descriptor)) {
        if(manual_shotgun::EmptyInsertionCasing(pawn)) {
            DLOG("Ithaca: suppressed native empty-reload casing during physical shell insertion");
            return;
        }
        if(!PumpCasingOwner(owner)) {
            o_PumpCasingSpawn(pawn,particle,bone,position,rotation,eventName,part);
            return;
        }
        AcquireSRWLockExclusive(&g_pumpLock);
        const int index=FindPumpOwner(owner,false);
        const auto now=GetTickCount64();
        if(index>=0 && index==g_pumpCurrent && !g_pumpLoading && pawn==g_pawn && PumpOwnerCurrent(owner)
            && now>=g_pumpOwners[index].updated && now-g_pumpOwners[index].updated<=250) {
            auto& state=g_pumpOwners[index];
            handled=state.casing.Capture(state.identity,state.casingCycle,descriptor);
        }
        ReleaseSRWLockExclusive(&g_pumpLock);
    }
    if(!handled) o_PumpCasingSpawn(pawn,particle,bone,position,rotation,eventName,part);
}
static void BoltCasingFeedback() {
    if(!o_PumpCasingSpawn || !manual_pistol::Mode())return;
    manual_pistol::Owner owner;
    fc2vr::weapons::CasingDescriptor descriptor;
    if(manual_pistol::Inspect(owner) && owner.key==M1903Key && manual_pistol::TakeBoltCasing(owner,descriptor)
        && owner.weapon==g_curWeapon && manual_pistol::Graph(owner)
        && fc2vr::weapons::ReplayCasing(descriptor,reinterpret_cast<uintptr_t>(owner.pawn),
            o_PumpCasingSpawn,fc2vr::weapons::CasingKind::M1903))
        LOG("bolt-184: M1903 casing emitted at manual bolt rear");
}
static void PumpCasingFeedback() {
    fc2vr::weapons::AttachmentOwner owner;
    fc2vr::weapons::CasingDescriptor descriptor;
    auto pawn=g_pawn;bool ready=false;
    const bool allowed=PumpCasingOwner(owner);
    const auto now=GetTickCount64();
    AcquireSRWLockExclusive(&g_pumpLock);
    for(auto& state:g_pumpOwners) if(state.identity) {
        if(!allowed || g_pumpLoading || !fc2vr::weapons::SameAttachment(state.owner,owner)
            || !PumpOwnerCurrent(state.owner) || g_pumpCurrent<0
            || g_pumpOwners[g_pumpCurrent].identity!=state.identity || now<state.updated || now-state.updated>250) {
            state.casing.Reset();state.casingCycle=0;
        } else if(state.casing.Take(state.identity,state.casingCycle,descriptor)) ready=true;
    }
    ReleaseSRWLockExclusive(&g_pumpLock);
    // Resolve the part/bone from the current pawn at replay, not the old shot
    // location. Calling the original avoids re-capture and touches no ammo.
    fc2vr::weapons::AttachmentOwner current;
    if(ready && pawn && pawn==g_pawn && PumpCasingOwner(current)
        && fc2vr::weapons::SameAttachment(owner,current)
        && fc2vr::weapons::ReplayIthacaCasing(descriptor,reinterpret_cast<uintptr_t>(pawn),o_PumpCasingSpawn))
        DLOG("Ithaca: native casing emitted at physical pump rear");
}
static bool InstallPumpCasing(uintptr_t base,bool knownImage,PatchFn patch) {
    if(!knownImage) return false;
    const auto address=gameaddr::Detect()==gameaddr::GOG
        ?fc2vr::weapons::CasingSpawnGog:fc2vr::weapons::CasingSpawnSteam;
    const bool installed=patch(base+(address-0x10000000u),fc2vr::weapons::CasingSpawnPrologue,
        sizeof fc2vr::weapons::CasingSpawnPrologue,(void*)&Hook_PumpCasingSpawn,(void**)&o_PumpCasingSpawn);
    InterlockedExchange(&g_pumpCasingSupported,installed);
    LOG("weapon-142: manual Ithaca casing deferral=%d",installed);
    return installed;
}
