// Scoped to one pair of native viewports. Equal sphere inputs can reuse their
// ordered IDs and SSE state. The native box path runs independently per eye.
namespace visibility_reuse {
using fc2vr::geometry_jobs::Record;
using fc2vr::geometry_jobs::Native;
constexpr unsigned MaxEntries=1024, MaxRecords=32768, MaxJob=2048, MaxGroups=16, MaxPlanes=96;
struct Key {
    unsigned sphereCount, groups, refine, mask, mxcsr, clipPlanes;
    float scale, position[3];
};
struct Entry {
    Key key;
    size_t offset;
    unsigned kept, finalMxcsr, planeCount;
    uint32_t groupCounts[MaxGroups];
    float planes[4*MaxPlanes], camera[7*4];
};
struct Stats {
    uint64_t leftJobs=0,leftRecords=0,rightJobs=0,rightRecords=0,hitJobs=0,hitRecords=0,hitIds=0;
    uint64_t keyMiss=0, recordMiss=0, empty=0, layout=0, sse=0, capacity=0;
};
static Entry entries[MaxEntries]{};
static Record records[MaxRecords]{};
static uint32_t results[MaxRecords]{}, auditOutput[MaxJob]{};
static unsigned entryCount=0,used=0;
static thread_local int dispatchEye=-1;
static bool verify=false, fault=false;
static unsigned currentFrame=0;
static Stats timed{},checked{};
static uint64_t mismatches=0;
static void BeginFrame(bool check, unsigned frame) {
    currentFrame = frame;
    entryCount = used = 0;
    verify = check;
}

class EyeScope {
public:
    EyeScope(bool enabled, int eye) : previous(dispatchEye) {
        dispatchEye = enabled && !fault ? eye : -1;
    }
    ~EyeScope() { dispatchEye = previous; }
    EyeScope(const EyeScope&) = delete;
    EyeScope& operator=(const EyeScope&) = delete;

private:
    int previous;
};

static void Report() {
    LOG("visibility reuse: left=%llu/%llu right=%llu/%llu hit=%llu/%llu ids=%llu "
        "keyMiss=%llu recordMiss=%llu empty=%llu layout=%llu sse=%llu capacity=%llu "
        "verified=%llu/%llu mismatch=%llu disabled=%d",
        timed.leftJobs, timed.leftRecords, timed.rightJobs, timed.rightRecords, timed.hitJobs,
        timed.hitRecords, timed.hitIds, timed.keyMiss, timed.recordMiss, timed.empty, timed.layout,
        timed.sse, timed.capacity, checked.hitJobs, checked.hitRecords, mismatches, int(fault));
}

template<bool Clip>
static bool Try(uint32_t* count,uint32_t* output,const void* camera,const float* position,float scale,
    uint32_t sphereCount,uint32_t boxCount,const Record* spheres,const Record* boxes,float unused,
    const float* planes,const uint32_t* counts,uint32_t groups,uint32_t refine,uint32_t mask,const Native& native) {
    using fc2vr::geometry_jobs::Process;
    if(dispatchEye<0 || fault)return false;
    auto& stats=verify?checked:timed;
    const auto mxcsr=_mm_getcsr();
    if (!sphereCount) { ++stats.empty; return false; }
    if(sphereCount>MaxJob || groups>MaxGroups || !count || !output || !spheres || !position
        || (Clip && !camera) || (groups && !counts)){
        ++stats.layout;return false;
    }
    if ((mxcsr & 0x1f80) != 0x1f80) { ++stats.sse; return false; }
    unsigned planeCount=0;
    for(unsigned i=0;i<groups;++i){
        if(counts[i]>MaxPlanes-planeCount){++stats.layout;return false;}
        planeCount+=counts[i];
    }
    if(planeCount && !planes){++stats.layout;return false;}
    const auto* cam=static_cast<const uint8_t*>(camera);
    const unsigned clipPlanes=Clip?(6+(cam[0x11c]!=0)):0;
    Key key{sphereCount,groups,refine,mask,mxcsr,clipPlanes,scale,{}};
    memcpy(key.position,position,sizeof key.position);
    const auto sphereBytes=sphereCount*sizeof(Record);
    const auto groupBytes=groups*sizeof(uint32_t);
    const auto planeBytes=planeCount*4*sizeof(float);
    const auto cameraBytes=clipPlanes*4*sizeof(float);
    auto spherePart=[&](uint32_t* n,uint32_t* out){
        Process<Clip>(n,out,camera,position,scale,sphereCount,0,spheres,nullptr,unused,planes,counts,groups,refine,mask,native);
    };
    auto boxPart=[&](){
        if(boxCount)Process<Clip>(count,output,camera,position,scale,0,boxCount,nullptr,boxes,unused,planes,counts,groups,refine,mask,native);
    };
    if(dispatchEye==0) {
        ++stats.leftJobs;stats.leftRecords+=sphereCount;
        if(entryCount==MaxEntries || sphereCount>MaxRecords-used){++stats.capacity;return false;}
        Entry& entry=entries[entryCount++];
        entry.key=key;entry.offset=used;entry.planeCount=planeCount;
        if(groupBytes)memcpy(entry.groupCounts,counts,groupBytes);
        if(planeBytes)memcpy(entry.planes,planes,planeBytes);
        if(cameraBytes)memcpy(entry.camera,cam+0x70,cameraBytes);
        memcpy(records+used,spheres,sphereBytes);
        const auto initial=*count;
        spherePart(count,output);
        entry.kept=*count-initial;
        entry.finalMxcsr=_mm_getcsr();
        if(entry.kept)memcpy(results+used,output+initial,entry.kept*sizeof(uint32_t));
        used+=sphereCount;
        boxPart();
        return true;
    }
    ++stats.rightJobs;stats.rightRecords+=sphereCount;
    bool metadataMatched=false;
    for(unsigned i=0;i<entryCount;++i){
        const Entry& entry=entries[i];
        if(memcmp(&entry.key,&key,sizeof key)!=0 || entry.planeCount!=planeCount
            || (groupBytes && memcmp(entry.groupCounts,counts,groupBytes))
            || (planeBytes && memcmp(entry.planes,planes,planeBytes))
            || (cameraBytes && memcmp(entry.camera,cam+0x70,cameraBytes)))continue;
        metadataMatched=true;
        if(memcmp(records+entry.offset,spheres,sphereBytes))continue;
        if(verify){
            uint32_t n=0;
            spherePart(&n,auditOutput);
            const auto actualMxcsr=_mm_getcsr();
            _mm_setcsr(mxcsr);
            if(n!=entry.kept || memcmp(auditOutput,results+entry.offset,n*sizeof(uint32_t))
                || actualMxcsr!=entry.finalMxcsr){
                ++mismatches;
                fault=true;
                LOG("visibility reuse replay mismatch: frame=%u count=%u/%u mxcsr=%x/%x; reuse disabled",currentFrame,n,entry.kept,actualMxcsr,entry.finalMxcsr);
                return false;
            }
        }
        ++stats.hitJobs;stats.hitRecords+=sphereCount;stats.hitIds+=entry.kept;
        const auto initial=*count;
        if(entry.kept)memcpy(output+initial,results+entry.offset,entry.kept*sizeof(uint32_t));
        *count=initial+entry.kept;
        _mm_setcsr(entry.finalMxcsr);
        boxPart();
        return true;
    }
    if(metadataMatched)++stats.recordMiss;else ++stats.keyMiss;
    return false;
}
} // namespace visibility_reuse
