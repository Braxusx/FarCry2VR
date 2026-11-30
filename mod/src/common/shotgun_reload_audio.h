#pragma once
#include "pump_audio.h"

namespace fc2vr::weapons {

// Native Ithaca reload-cycle cue: one shell entering the tube. The wrapper's
// switch can choose any of these three audio/data packages; own the complete
// graph while a voice is alive, independently of the pump/contact cue leases.
inline constexpr std::uint32_t ShotgunInsertCue=0x004B27D0u;
inline constexpr std::array<std::uint32_t,4> ShotgunInsertPackages{
    ShotgunInsertCue,0x8045C2A9u,0x8045C2AAu,0x8045C2B6u};

class ShotgunReloadAudioLease {
public:
    ShotgunReloadAudioLease() { voices.fill(UINT32_MAX); }
    ShotgunReloadAudioLease(const ShotgunReloadAudioLease&)=delete;
    ShotgunReloadAudioLease& operator=(const ShotgunReloadAudioLease&)=delete;
    template<class Acquire,class Release,class Playing>
    void Maintain(std::uint64_t owner,std::uint64_t now,Acquire acquire,Release release,Playing playing) {
        for(auto& voice:voices) if(ValidPumpVoice(voice) && !playing(voice)) voice=UINT32_MAX;
        currentOwner=owner;
        if(!owner) {
            if(VoiceCount()==0) {
                for(auto& resource:resources) if(resource.object) {release(resource);resource={};}
                attempted=false;
            }
            return;
        }
        if(attempted && now>=lastAttempt && now-lastAttempt<250) return;
        bool complete=true;
        for(const auto& resource:resources) complete=complete && resource.object;
        if(complete) return;
        attempted=true;lastAttempt=now;
        for(unsigned i=0;i<resources.size();++i)
            if(!resources[i].object) acquire(resources[i],ShotgunInsertPackages[i]);
    }
    template<class Ready>
    bool ReadyFor(std::uint64_t owner,Ready ready) const {
        if(!owner || owner!=currentOwner || VoiceCount()>=voices.size()) return false;
        for(const auto& resource:resources)
            if(!resource.object || !ready(resource)) return false;
        return true;
    }
    bool Track(std::uint32_t voice) {
        if(!ValidPumpVoice(voice)) return false;
        for(auto& slot:voices) if(slot==voice) return true;
        for(auto& slot:voices) if(!ValidPumpVoice(slot)) {slot=voice;return true;}
        return false;
    }
    std::size_t VoiceCount() const {
        std::size_t result=0;
        for(auto voice:voices) if(ValidPumpVoice(voice)) ++result;
        return result;
    }
private:
    std::array<PumpSoundResource,ShotgunInsertPackages.size()> resources{};
    std::array<std::uint32_t,8> voices{};
    std::uint64_t currentOwner=0,lastAttempt=0;
    bool attempted=false;
};
} // namespace fc2vr::weapons
