// Included inside namespace arms, after Bone and the shared skeleton globals.
// Candidate discovery only: a matching hash does NOT establish vehicle ownership.
// No native model, local, physics, input or presentation bytes are ever written.
static void TraceWheelSkeleton(uint8_t* skel) {
    using namespace fc2vr::diagnostic;
    static SRWLOCK mutex=SRWLOCK_INIT;
    if (!TryAcquireSRWLockExclusive(&mutex)) return;
    struct Guard { SRWLOCK* p; ~Guard() { ReleaseSRWLockExclusive(p); } } guard{&mutex};
    struct Candidate {
        WheelTraceKey key{}; WheelNeutral neutral;
        ULONGLONG sample=0,log=0,seen=0;
        float span[3]{};
    };
    struct Checked { uintptr_t skel=0,bones=0; int count=0; ULONGLONG time=0; };
    static Candidate candidates[4];
    static Checked checked[32]; static unsigned nextChecked=0;
    static ULONGLONG scanWindow=0;static unsigned scans=0;
    static ULONGLONG inputTime=0;
    static bool queried=false,active=false;
    static float desired=0,axis=0;
    static uint64_t generation=0;
    static const volatile uint8_t* player=nullptr;
    static unsigned lines=0;
    static ULONGLONG coverageTime=0;
    static unsigned hierarchyCalls=0,otherCalls=0,candidateSamples=0;
    if (lines>=120) return;
    const ULONGLONG now=GetTickCount64();
    if (!queried || now-inputTime>=50) {
        float nextDesired=0,nextAxis=0; uint64_t nextGeneration=0;
        const bool nextActive=controls::WheelTraceInput(nextDesired,nextAxis,nextGeneration);
        if (!nextActive || !active || nextGeneration!=generation || player!=g_playerSkel) {
            for (auto& c:candidates) c=Candidate{};
            for (auto& c:checked) c=Checked{};
        }
        active=nextActive;desired=nextDesired;axis=nextAxis;generation=nextGeneration;
        player=g_playerSkel;inputTime=now;queried=true;
    }
    if (!active) { coverageTime=0;hierarchyCalls=otherCalls=candidateSamples=0;return; }
    if (!skel) return;
    if (!coverageTime) coverageTime=now;
    ++hierarchyCalls;if(skel!=g_playerSkel) ++otherCalls;
    if (now-coverageTime>=2000) {
        ++lines;
        LOG("wheel-probe: coverage hold=%llu hierarchyCalls=%u nonPlayerCalls=%u candidateSamples=%u desired=%.2f axis=%.4f line=%u/120",
            (unsigned long long)generation,hierarchyCalls,otherCalls,candidateSamples,desired,axis,lines);
        coverageTime=now;hierarchyCalls=otherCalls=candidateSamples=0;
    }
    if (lines>=120 || skel==g_playerSkel || IsBadReadPtr(skel+0x20,16)) return;
    const Bone* bones=*(Bone**)(skel+0x20); const int count=*(int*)(skel+0x2C);
    if (!bones || count<=0 || count>512) return;
    Candidate* entry=nullptr;
    for (auto& c:candidates) if (c.key.skeleton==(uintptr_t)skel) {
        if (c.key.bones!=(uintptr_t)bones || c.key.count!=count || now-c.seen>750) c=Candidate{};
        else entry=&c;
        break;
    }
    if (!entry) {
        for (const auto& c:checked) if(c.skel==(uintptr_t)skel && c.bones==(uintptr_t)bones
            && c.count==count && now-c.time<500) return;
        if(now-scanWindow>=100) {scanWindow=now;scans=0;}
        if(scans>=32) return; // bound discovery even with more than 32 native rigs
        ++scans;
        checked[nextChecked++%32]={(uintptr_t)skel,(uintptr_t)bones,count,now};
        if (IsBadReadPtr(bones,sizeof(Bone)*count)) return;
        int wheel=-1;
        for (int i=0;i<count;++i) if (bones[i].hash==0x338f7d0c) {
            if (wheel>=0) return; // duplicate hash is ambiguous
            wheel=i;
        }
        if (wheel<0 || bones[wheel].parent<0 || bones[wheel].parent>=count
            || bones[wheel].parent==wheel) return;
        for (auto& c:candidates) if (!c.key.skeleton) { entry=&c;break; }
        if (!entry) { // fixed storage; only reclaim an expired candidate
            for (auto& c:candidates) if (now-c.seen>750) { entry=&c;break; }
        }
        if (!entry) return;
        *entry=Candidate{};
        entry->key={(uintptr_t)skel,(uintptr_t)bones,generation,count,wheel,bones[wheel].parent};
        float low[3]={},high[3]={};bool first=true;
        for (int i=0;i<count;++i) {
            const float* p=bones[i].model+12;
            if (!std::isfinite(p[0]) || !std::isfinite(p[1]) || !std::isfinite(p[2])) continue;
            for (int j=0;j<3;++j) { if(first || p[j]<low[j])low[j]=p[j];if(first || p[j]>high[j])high[j]=p[j]; }
            first=false;
        }
        for (int j=0;j<3;++j) entry->span[j]=high[j]-low[j];
    }
    entry->seen=now;
    if (entry->sample && now-entry->sample<100) return;
    entry->sample=now;
    ++candidateSamples;
    if (IsBadReadPtr(bones,sizeof(Bone)*count)) { *entry=Candidate{};return; }
    const auto key=entry->key;
    if (bones[key.wheel].hash!=0x338f7d0c || bones[key.wheel].parent!=key.parent) { *entry=Candidate{};return; }
    float wheel[16],parent[16],relative[16];
    WheelCopyAffine(bones[key.wheel].model,wheel);WheelCopyAffine(bones[key.parent].model,parent);
    WheelTraceSample result;
    const bool valid=WheelRelative(wheel,parent,relative)
        && entry->neutral.Observe(key,now*.001,desired,axis,relative,result);
    if (!valid) entry->neutral.Reset();
    if (entry->log && now-entry->log<500) return;
    entry->log=now;++lines;
    LOG("wheel-probe: CANDIDATE skel=%p bones=%p n=%d wheel=%d hash=%08x parent=%d phash=%08x hold=%llu desired=%.2f axis=%.4f rigid=%d neutral=%d nativeMagnitude=%.2f wheelModel=(%.3f,%.3f,%.3f) parentModel=(%.3f,%.3f,%.3f) span=(%.3f,%.3f,%.3f) line=%u/120",
        skel,bones,count,key.wheel,0x338f7d0cu,key.parent,bones[key.parent].hash,
        (unsigned long long)generation,desired,axis,valid?1:0,result.calibrated?1:0,result.degrees,
        wheel[12],wheel[13],wheel[14],parent[12],parent[13],parent[14],
        entry->span[0],entry->span[1],entry->span[2],lines);
}
