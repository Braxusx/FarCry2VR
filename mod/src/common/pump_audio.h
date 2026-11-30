#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace fc2vr::weapons {

// Native sound resources own an object reference and, after Activate, a load
// reference. Their destructor releases both; copying a handle is not ownership.
struct PumpSoundResource { std::uint32_t object=0, flags=0; };
static_assert(sizeof(PumpSoundResource)==8,"native sound resource handle");
inline constexpr std::uint32_t PumpSoundPackage(bool rear) {
    return rear?0x004B27D2u:0x004B27D1u;
}
// Each group is the native cue wrapper plus every audio/data package its
// switch can select. A registered audio leaf is not a Play2D cue: the cue's
// type-1 payload+8 is a child handle, while the audio leaf stores a byte count.
// Keep native switch selection authoritative; never modify global parameters.
inline constexpr std::array<std::uint32_t,8> PumpSoundPackages{
    0x004B27D2,0x8045C2AF,0x8045C2AD,0x8045C2B0,
    0x004B27D1,0x8045C2AB,0x8045C2B5,0x8045C2AC};
inline constexpr bool ValidPumpVoice(std::uint32_t voice) {
    return voice!=UINT32_MAX && voice!=UINT32_MAX-1;
}
struct PumpAudioProfile {
    std::uint32_t get,activate,release,ready,playing,resourceVtable,managerVtable,manager;
};
inline constexpr PumpAudioProfile PumpAudioGog{
    0x616700,0x4D65B0,0x4D68B0,0x2964D0,0x613920,0xDFA9B8,0xDFA8B8,0x15982E4};
inline constexpr PumpAudioProfile PumpAudioSteam{
    0x6242F0,0x4E3D70,0x587F40,0x2982A0,0x6214F0,0xE82E10,0xE82D10,0x1648F04};
inline constexpr unsigned char PumpGetPrefix[]={0x8B,0x44,0x24,0x08,0x81,0xEC,0x0C,0x01,0x00,0x00};
inline constexpr unsigned char PumpActivatePrefix[]={0x80,0x79,0x04,0x00,0x75,0x0D,0xC6,0x41,0x04,0x01,0x8B,0x09,0x8B,0x01,0x8B,0x50,0x08,0xFF,0xE2,0xC3};
inline constexpr unsigned char PumpReleasePrefix[]={0x56,0x8B,0x31,0x85,0xF6,0x74,0x1F,0x80,0x79,0x04,0x00,0x74,0x09,0x8B,0x06,0x8B,0x50,0x0C,0x8B,0xCE,0xFF,0xD2,0x83,0x46,0x04,0xFF};
inline constexpr unsigned char PumpReadyPrefix[]={0x8B,0x41,0x34,0x3B,0x41,0x2C,0x75,0x0F};
inline constexpr unsigned char PumpPlayingPrefix[]={0x56,0x8B,0x74,0x24,0x08,0x83,0xFE,0xFF,0x74,0x1E,0x8B,0x01,0x8B,0x50,0x1C,0xFF,0xD2};

template<class Read>
bool MatchPumpAudioImage(std::uintptr_t base,bool knownImage,const PumpAudioProfile& p,Read read) {
    if(!base || !knownImage) return false;
    auto match=[&](std::uint32_t rva,const auto& bytes) {
        std::array<unsigned char,sizeof bytes> actual{};
        return read(base+rva,actual.data(),actual.size()) && !std::memcmp(actual.data(),bytes,actual.size());
    };
    std::uint32_t ready=0,playing=0;
    return match(p.get,PumpGetPrefix) && match(p.activate,PumpActivatePrefix)
        && match(p.release,PumpReleasePrefix) && match(p.ready,PumpReadyPrefix)
        && match(p.playing,PumpPlayingPrefix)
        && read(base+p.resourceVtable+0x18,&ready,4) && ready==base+p.ready
        && read(base+p.managerVtable+0xC4,&playing,4) && playing==base+p.playing;
}

// Gameplay-thread only. Resource callbacks are the audited native getter,
// activate and destructor. Active voices keep their cue/data graph resident even if
// manual mode or weapon ownership changes. Never unload on a wall-clock timer:
// a paused native voice can outlive its nominal sample duration.
template<const auto& Packages>
class NativeCueLease {
public:
    NativeCueLease() { voices.fill(UINT32_MAX); }
    NativeCueLease(const NativeCueLease&)=delete;
    NativeCueLease& operator=(const NativeCueLease&)=delete;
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
        bool complete=true;for(const auto& resource:resources) complete=complete && resource.object;
        if(complete) return;
        attempted=true;lastAttempt=now;
        for(unsigned i=0;i<resources.size();++i)
            if(!resources[i].object) acquire(resources[i],Packages[i]);
    }
    template<class Ready>
    bool ReadyFor(std::uint64_t owner,unsigned first,unsigned count,Ready ready) const {
        if(!owner || owner!=currentOwner || VoiceCount()>=voices.size() || first>=resources.size()
            || !count || count>resources.size()-first) return false;
        for(unsigned i=first;i<first+count;++i)
            if(!resources[i].object || !ready(resources[i])) return false;
        return true;
    }
    bool Track(std::uint32_t voice) {
        if(!ValidPumpVoice(voice)) return false;
        for(auto& slot:voices) if(slot==voice) return true;
        for(auto& slot:voices) if(!ValidPumpVoice(slot)) {slot=voice;return true;}
        return false;
    }
    std::size_t VoiceCount() const {
        std::size_t result=0;for(auto voice:voices) if(ValidPumpVoice(voice)) ++result;return result;
    }
private:
    std::array<PumpSoundResource,Packages.size()> resources{};
    std::array<std::uint32_t,8> voices{};
    std::uint64_t currentOwner=0,lastAttempt=0;
    bool attempted=false;
};
class PumpAudioLease : public NativeCueLease<PumpSoundPackages> {
public:
    template<class Ready>
    bool ReadyFor(std::uint64_t owner,bool rear,Ready ready) const {
        return NativeCueLease::ReadyFor(owner,rear?0:4,4,ready);
    }
};
} // namespace fc2vr::weapons
