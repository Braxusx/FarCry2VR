// Private PCM excerpts from the locally installed pistol reload recording.
// Process-lifetime buffers remain valid for asynchronous WinMM playback.
namespace pistol_audio {
static std::vector<uint8_t> clips[3];
static void Load() {
    static bool attempted=false;if(attempted)return;
    const std::string ini=g_ini;const auto slash=ini.find_last_of("\\/");if(slash==std::string::npos)return;
    attempted=true;
    const char* names[]={"fc2vr_mag_insert.wav","fc2vr_slide_pull.wav","fc2vr_slide_release.wav"};
    for(unsigned i=0;i<3;++i) {
        if(!clips[i].empty())continue;
        const auto path=ini.substr(0,slash+1)+names[i];
        if(FILE* file=fopen(path.c_str(),"rb")) {
            std::vector<uint8_t> bytes(65537);const auto n=fread(bytes.data(),1,bytes.size(),file);fclose(file);
            if(fc2vr::pistol::ValidCueWave(bytes.data(),n)){bytes.resize(n);clips[i]=std::move(bytes);}
        }
    }
    LOG("pistol-155: local cue bytes insert=%u pull=%u release=%u",unsigned(clips[0].size()),unsigned(clips[1].size()),unsigned(clips[2].size()));
}
}
static void PlayPistolReloadCue(fc2vr::pistol::Cue cue) {
    pistol_audio::Load();
    const auto& bytes=pistol_audio::clips[unsigned(cue)];
    if(!bytes.empty())PlaySoundA(reinterpret_cast<const char*>(bytes.data()),nullptr,SND_MEMORY|SND_ASYNC|SND_NODEFAULT);
}
