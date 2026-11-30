// Gameplay-thread only. Reuse audited native cue/package ownership; no invented
// sound, extracted media or animation-event handle is created for impacts.
namespace unjam_audio {
static fc2vr::weapons::PumpAudioLease lease;
static uintptr_t ownerIdentity=0;
}
static void PrepareUnjamCues(){}
static void MaintainUnjamAudio(void* owner,uint32_t key,uint64_t now) {
    unjam_audio::ownerIdentity=owner==g_curWeapon&&WeaponPresentationAllowed()
        &&fc2vr::unjam_audio::ForWeapon(key)==fc2vr::unjam_audio::Route::IthacaClose
        ?reinterpret_cast<uintptr_t>(owner):0;
    if(g_pumpAudioInstalled)unjam_audio::lease.Maintain(unjam_audio::ownerIdentity,now,
        PumpAudioAcquire,PumpAudioRelease,PumpAudioPlaying);
}
static void PlayUnjamCue(void* owner,uint32_t key,bool /*shake*/) {
    if(!owner||owner!=g_curWeapon||key!=g_typeKey||!WeaponPresentationAllowed())return;
    const auto route=fc2vr::unjam_audio::ForWeapon(key);
    if(route==fc2vr::unjam_audio::Route::PistolRelease) {
        // The accepted private pistol slide-release excerpt is a mechanical
        // click. Missing private media remains silent, with no synth fallback.
        PlayPistolReloadCue(fc2vr::pistol::Cue::Release);return;
    }
    if(route!=fc2vr::unjam_audio::Route::IthacaClose||!g_pumpAudioInstalled
        ||unjam_audio::ownerIdentity!=reinterpret_cast<uintptr_t>(owner))return;
    if(!unjam_audio::lease.ReadyFor(unjam_audio::ownerIdentity,false,PumpAudioResourceReady))return;
    unsigned stage=0;
    const auto voice=PlayIthacaFeedback(owner,fc2vr::unjam_audio::IthacaImpactCue,&stage,true);
    unjam_audio::lease.Track(voice);
    if(!fc2vr::weapons::ValidPumpVoice(voice)) {
        static unsigned failures=0;
        if(++failures<=4)LOG("weapon-contact-159: native impact cue unavailable (handle %08x, stage %u)",voice,stage);
    }
}
