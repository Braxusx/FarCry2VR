namespace radio_music_mix {

using SetGain=void (__thiscall*)(void*,const void*,int,float,float);
struct Profile {
    uintptr_t setter, vtableSlot, engineSlot, musicParameter, musicEnabled;
    uintptr_t globalObject, worldMusicConfig, worldManager;
};
constexpr Profile gog{0x10614b40,0x10dfa944,0x115982e4,0x10ef3f9c,0x10ef3f60,
    0x1159b604,0x1159b558,0x1159b578};
constexpr Profile steam{0x10622730,0x10e82d9c,0x11648f04,0x10f9afe4,0x10f9afa8,
    0x1164c224,0x1164c178,0x1164c198};
constexpr float silenceDb=-96.f; // Native Music Off gain, without its stop-event dispatch.
struct MusicGain {
    int object=-1;
    float nativeDb=0;
    bool hasNativeDb=false, suppressed=false;
};
static SRWLOCK musicLock=SRWLOCK_INIT;
static SetGain setGain=nullptr;
static Profile native{};
static void* engine=nullptr;
static MusicGain gains[8]{};
static bool suppress=false;

template<class T> static T Read(uintptr_t address) {
    T value{};
    if (address) ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<const void*>(address),
        &value,sizeof value,nullptr);
    return value;
}
static MusicGain* FindGain(int object) {
    for (auto& gain:gains) if (gain.object==object) return &gain;
    for (auto& gain:gains) {
        if (gain.object!=-1) continue;
        gain.object=object;
        return &gain;
    }
    return nullptr;
}

static void __fastcall OnGain(void* self,void*,const void* parameter,int object,float db,float seconds) {
    if (reinterpret_cast<uintptr_t>(parameter)!=native.musicParameter || object<0) {
        setGain(self,parameter,object,db,seconds);
        return;
    }
    AcquireSRWLockExclusive(&musicLock);
    if (self==engine && radio::TrackCount()>0) {
        if (auto* gain=FindGain(object)) {
            gain->hasNativeDb=true;
            gain->nativeDb=db;
            if(suppress) {
                gain->suppressed=true;
                db=silenceDb;
                seconds=0;
            }
        }
    }
    setGain(self,parameter,object,db,seconds);
    ReleaseSRWLockExclusive(&musicLock);
}

static void Tick() {
    if (!setGain || radio::TrackCount()<=0) return;
    const bool requested=radio::MusicPriorityRequested();
    const auto current=Read<void*>(native.engineSlot);
    AcquireSRWLockExclusive(&musicLock);
    if (current!=engine) {
        engine=current;
        for (auto& gain:gains) gain={};
        suppress=false;
    }
    if (engine && (requested || suppress)) {
        const auto count=Read<int>(reinterpret_cast<uintptr_t>(engine)+0x44);
        const auto config=Read<uintptr_t>(native.worldMusicConfig);
        const auto world=Read<uintptr_t>(native.worldManager);
        const int objects[]={Read<int>(native.globalObject),
            config && world && Read<uintptr_t>(world+0xc) ? Read<int>(config+0x10) : -1};
        bool valid=false;
        for (int object:objects) {
            if (object<0 || object>=count) continue;
            valid=true;
            FindGain(object);
        }
        const bool musicEnabled=Read<uint8_t>(native.musicEnabled)!=0;
        for (auto& gain:gains) {
            if (gain.object<0 || gain.object>=count || gain.suppressed==requested) continue;
            if (requested && gain.object!=objects[0] && gain.object!=objects[1]) continue;
            const float restore=musicEnabled?(gain.hasNativeDb?gain.nativeDb:0.f):silenceDb;
            setGain(engine,reinterpret_cast<const void*>(native.musicParameter),gain.object,
                requested?silenceDb:restore,0.f);
            gain.suppressed=requested;
        }
        if (suppress!=requested && valid)
            LOG("radio: game soundtrack %s",requested?"suppressed":"restored to game setting");
        suppress=requested;
        // Preserve the last gain requested by the game through repeated radio sessions.
        if (!suppress) for (auto& gain:gains)
            if(gain.object!=objects[0] && gain.object!=objects[1]) gain={};
        radio::SetMusicPriorityStatus(valid,requested);
    } else {
        // Arm the first handshake only when the native audio engine is available.
        radio::SetMusicPriorityStatus(engine!=nullptr,false);
    }
    ReleaseSRWLockExclusive(&musicLock);
}

static void Install(uintptr_t base,notebook::PatchFn patch) {
    if (!gameaddr::Verified()) return;
    const auto& source=gameaddr::Detect()==gameaddr::Steam?steam:gog;
    const auto at=[&](uintptr_t preferred){return base+preferred-0x10000000u;};
    native={at(source.setter),at(source.vtableSlot),at(source.engineSlot),at(source.musicParameter),
        at(source.musicEnabled),at(source.globalObject),at(source.worldMusicConfig),at(source.worldManager)};
    constexpr uint8_t prefix[]={0x56,0x57,0x8b,0xf9,0x8b,0x07};
    if (Read<uintptr_t>(native.vtableSlot)==native.setter) {
        patch(native.setter,prefix,sizeof prefix,reinterpret_cast<void*>(&OnGain),
            reinterpret_cast<void**>(&setGain));
    }
    LOG("radio: native soundtrack handoff %s",setGain?"installed":"unavailable");
}

} // namespace radio_music_mix
