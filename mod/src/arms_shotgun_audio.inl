// Gameplay-thread only. This lease belongs to shell insertion, independently
// of native pump and support-hand contact feedback resource ownership.
namespace shotgun_reload_audio {
static fc2vr::weapons::ShotgunReloadAudioLease lease;
static uintptr_t ownerIdentity=0;
}
static void MaintainShotgunReloadAudio(void* owner,uint64_t now) {
    shotgun_reload_audio::ownerIdentity=owner==g_curWeapon && g_typeKey==0x29630135u
        && WeaponPresentationAllowed() ? reinterpret_cast<uintptr_t>(owner):0;
    if(g_pumpAudioInstalled) shotgun_reload_audio::lease.Maintain(shotgun_reload_audio::ownerIdentity,now,
        PumpAudioAcquire,PumpAudioRelease,PumpAudioPlaying);
}
static void PlayShotgunInsertCue(void* owner) {
    if(!owner || owner!=g_curWeapon || g_typeKey!=0x29630135u || !WeaponPresentationAllowed()
        || !g_pumpAudioInstalled || shotgun_reload_audio::ownerIdentity!=reinterpret_cast<uintptr_t>(owner)) return;
    if(!shotgun_reload_audio::lease.ReadyFor(shotgun_reload_audio::ownerIdentity,PumpAudioResourceReady)) return;
    unsigned stage=0;
    const auto voice=PlayIthacaFeedback(owner,fc2vr::weapons::ShotgunInsertCue,&stage,false);
    shotgun_reload_audio::lease.Track(voice);
    if(!fc2vr::weapons::ValidPumpVoice(voice)) {
        static unsigned failures=0;
        if(++failures<=4) LOG("shotgun-reload-160: native insertion cue unavailable (handle %08x, stage %u)",voice,stage);
    }
}
