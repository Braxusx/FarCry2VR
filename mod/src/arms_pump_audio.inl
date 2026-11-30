// Included inside namespace arms, before arms_pump.inl. All calls occur on
// HandInteract's gameplay thread. No media is bundled or extracted at runtime.
static fc2vr::weapons::PumpAudioProfile g_pumpAudioProfile{};
static fc2vr::weapons::PumpAudioLease g_pumpAudioLease;
static bool g_pumpAudioInstalled=false;
static bool PumpAudioRead(uintptr_t address,void* out,size_t size) {
    return fc2vr::diagnostics::CopyReadable(address,out,size)==size;
}
static bool InstallPumpAudio(uintptr_t base,bool knownImage) {
    g_pumpAudioProfile=gameaddr::Detect()==gameaddr::GOG?fc2vr::weapons::PumpAudioGog:fc2vr::weapons::PumpAudioSteam;
    g_pumpAudioInstalled=fc2vr::weapons::MatchPumpAudioImage(base,knownImage,g_pumpAudioProfile,PumpAudioRead);
    return g_pumpAudioInstalled;
}
static void PumpAudioRelease(fc2vr::weapons::PumpSoundResource& resource) {
    using Release=void (__fastcall *)(void*,void*);
    reinterpret_cast<Release>(g_base+g_pumpAudioProfile.release)(&resource,nullptr);
    resource={};
}
static void PumpAudioAcquire(fc2vr::weapons::PumpSoundResource& resource,uint32_t package) {
    using Get=void* (__cdecl *)(void*,uint32_t,const char*);
    using Activate=void (__fastcall *)(void*,void*);
    reinterpret_cast<Get>(g_base+g_pumpAudioProfile.get)(&resource,package,nullptr);
    if(!resource.object) return;
    uint32_t vtable=0;
    if(!PumpAudioRead(resource.object,&vtable,4) || vtable!=g_base+g_pumpAudioProfile.resourceVtable) {
        PumpAudioRelease(resource);return;
    }
    reinterpret_cast<Activate>(g_base+g_pumpAudioProfile.activate)(&resource,nullptr);
}
static bool PumpAudioPlaying(uint32_t voice) {
    uint32_t manager=0,vtable=0;
    if(!PumpAudioRead(g_base+g_pumpAudioProfile.manager,&manager,4) || !manager
        || !PumpAudioRead(manager,&vtable,4) || vtable!=g_base+g_pumpAudioProfile.managerVtable)
        return true; // Unknown shutdown state must not unload a live voice's data.
    using Playing=bool (__fastcall *)(void*,void*,uint32_t);
    return reinterpret_cast<Playing>(g_base+g_pumpAudioProfile.playing)(reinterpret_cast<void*>(manager),nullptr,voice);
}
static bool PumpAudioResourceReady(const fc2vr::weapons::PumpSoundResource& resource) {
    using Ready=bool (__fastcall *)(void*,void*);
    return reinterpret_cast<Ready>(g_base+g_pumpAudioProfile.ready)(reinterpret_cast<void*>(resource.object),nullptr);
}
static void MaintainPumpAudio(uint64_t ownerIdentity,uint64_t now) {
    if(g_pumpAudioInstalled)
        g_pumpAudioLease.Maintain(ownerIdentity,now,PumpAudioAcquire,PumpAudioRelease,PumpAudioPlaying);
}
static bool PumpAudioReady(uint64_t ownerIdentity,bool rear) {
    return g_pumpAudioInstalled && g_pumpAudioLease.ReadyFor(ownerIdentity,rear,PumpAudioResourceReady);
}
static void TrackPumpAudioVoice(uint32_t voice) {g_pumpAudioLease.Track(voice);}
