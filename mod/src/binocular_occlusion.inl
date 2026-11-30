// Steam and GOG D3D10 main-world culling. Include after V3, g_frame, g_base and gameaddr.
#include "common/binocular_geometry.h"
#include "common/binocular_abi.h"
#include <new>
#include <xmmintrin.h>

namespace binocular_occlusion {
namespace abi=fc2vr::binocular_abi;
namespace geometry=fc2vr::binocular_geometry;
using geometry::Plane;
using geometry::MaxMono;
using geometry::MaxFaces;
using geometry::MaxEdges;
constexpr unsigned MaxCandidates=4096,MaxBudget=4096;
constexpr size_t MaxSourceBytes=512u*1024u;
struct Candidate {const uint8_t* record;float priority;};
template<class T> struct Vec {T* data;uint32_t size,encoding;};
static_assert(sizeof(Candidate)==8 && sizeof(Vec<Plane>)==12);
template<class T> static T Read(const void* p,size_t offset) {
    T value;std::memcpy(&value,static_cast<const uint8_t*>(p)+offset,sizeof value);return value;
}
template<class T> static T Game(uint32_t rva){return reinterpret_cast<T>(g_base+rva);}
using Setup=void (__thiscall*)(void*,void*,const void*,const float*,const float*,float,uint32_t,void*);
using Run=uintptr_t (__thiscall*)(void*,void*,const void*);
using Build=void (__thiscall*)(void*,Vec<Plane>*,Vec<uint32_t>*,const float*,const float*);
using Sort=void (__cdecl*)(Candidate*,Candidate*,uint32_t,uint32_t);
using Resolve=void* (__thiscall*)(void*,const void*);
using Append=void* (__thiscall*)(void*,void*,uint32_t);

struct Cache {
    bool valid=false;
    unsigned frame=0;
    const void* owner=nullptr;
    DWORD thread=0;
    uint32_t mxcsr=0,savedFlags=0,count=0,planes=0;
    size_t sourceBytes=0;
    uint8_t source[MaxSourceBytes];
    uint32_t group[MaxCandidates];
    Plane output[MaxBudget];
};
struct Workspace {
    Cache cache;
    alignas(16) uint8_t culler[0x60];
    alignas(16) float signedFace[MaxFaces];
    alignas(16) Plane mono[2][MaxMono],merged[MaxMono*2];
    Candidate list[MaxCandidates];
};
struct Eye {
    const uint8_t* camera=nullptr;
    float origin[2][3]{};
    uint32_t frame=0;
    int index=0;
    void* prepared=nullptr;
    bool built=false;
};
// Exactly one active render thread can use the scratch. Engine jobs only see
// Dunia-owned output vectors. Cache overflow still permits a full rebuild.
static Workspace* work=nullptr;
static Eye* eye=nullptr;
static bool installed=false;
static const abi::Profile* profile=nullptr;
extern "C" {
    void* volatile binocularGateObject asm("fc2vr_binocular_gate_object")=nullptr;
    volatile LONG binocularRenderThread asm("fc2vr_binocular_render_thread")=0;
}
static bool OnRenderThread() {
    return DWORD(InterlockedCompareExchange(&binocularRenderThread,0,0))==GetCurrentThreadId();
}
// Replace MOV EAX,[ESI+4] and CMP [EAX+70],zero at the audited primary culling branches.
// Preserve the config in EAX, every other register, both floating-point states
// and the following JNE. The Win32 x86 TEB stores the current thread ID at +24.
#define FC2VR_BINOCULAR_GATE(zero) \
    "movl 4(%esi), %eax\n\t" \
    "cmpl fc2vr_binocular_gate_object, %esi\n\tjne 1f\n\t" \
    "pushl %ecx\n\tmovl %fs:0x24, %ecx\n\t" \
    "cmpl fc2vr_binocular_render_thread, %ecx\n\tpopl %ecx\n\tjne 1f\n\t" \
    "cmpl " zero ", " zero "\n\tretl\n\t" \
    "1: cmpl " zero ", 0x70(%eax)\n\tretl"
__attribute__((naked,noinline)) static void SetupGate(){__asm__ volatile(FC2VR_BINOCULAR_GATE("%ebx"));}
__attribute__((naked,noinline)) static void RunGate(){__asm__ volatile(FC2VR_BINOCULAR_GATE("%edi"));}
#undef FC2VR_BINOCULAR_GATE

class GateScope {
    void* previous;
public:
    explicit GateScope(void* self):previous(binocularGateObject){binocularGateObject=self;}
    ~GateScope(){binocularGateObject=previous;}
};
class EyeScope {
    Eye current{};
    Eye* previous=nullptr;
    bool entered=false,owns=false;
public:
    EyeScope(const uint8_t* camera,const V3& left,const V3& right,int index,bool normal) {
        if(!installed)return;
        const LONG tid=LONG(GetCurrentThreadId());
        const LONG other=InterlockedCompareExchange(&binocularRenderThread,tid,0);
        if(other && other!=tid)return;
        entered=true;owns=other==0;previous=eye;eye=nullptr;
        if(!normal || !camera || (index!=0 && index!=1))return;
        const float positions[2][3]={{left.x,left.y,left.z},{right.x,right.y,right.z}};
        double separation=0;
        for(unsigned j=0;j<3;++j) {
            if(!std::isfinite(positions[0][j]) || !std::isfinite(positions[1][j]))return;
            const double dx=double(positions[0][j])-positions[1][j];separation+=dx*dx;
        }
        if(!(separation>1e-8 && separation<1.0))return;
        if(!work)work=new(std::nothrow) Workspace{};
        if(!work)return;
        std::memcpy(current.origin,positions,sizeof positions);
        current.camera=camera;current.frame=g_frame;current.index=index;eye=&current;
    }
    ~EyeScope(){
        if(!entered)return;
        eye=previous;
        if(owns)InterlockedExchange(&binocularRenderThread,0);
    }
    EyeScope(const EyeScope&)=delete;
    EyeScope& operator=(const EyeScope&)=delete;
};
static bool MatchesEye(void* self) {
    return eye && self && eye->prepared==self && eye->frame==g_frame
        && Read<const void*>(self,0x84)==eye->camera+0x22c
        && Read<const void*>(self,0x88)==eye->camera+0x1f0
        && Read<uint32_t>(self,0x90)==UINT32_MAX;
}
static void __fastcall PrimarySetup(void* self,void*,void* callbacks,const void* frustum,
        const float* position,const float* direction,float scale,uint32_t mask,void* queue) {
    const auto native=Game<Setup>(profile->setup);
    if(OnRenderThread() && eye && self && !direction && mask==UINT32_MAX && eye->frame==g_frame
        && frustum==eye->camera+0x22c && static_cast<const void*>(position)==eye->camera+0x1f0) {
        const void* cfg=Read<void*>(self,4);
        if(cfg && Read<uint32_t>(cfg,0x70)<=1) {
            eye->prepared=self;eye->built=false;
            GateScope gate(self);native(self,callbacks,frustum,position,direction,scale,mask,queue);return;
        }
    }
    native(self,callbacks,frustum,position,direction,scale,mask,queue);
}
static uintptr_t __fastcall PrimaryRun(void* self,void*,void* queue,const void* label) {
    const auto native=Game<Run>(profile->traverse);
    if(!OnRenderThread() || !MatchesEye(self) || !eye->built)return native(self,queue,label);
    GateScope gate(self);
    const auto result=native(self,queue,label);eye->prepared=nullptr;eye->built=false;return result;
}
template<class T> static Vec<T> Bounded(T* p,uint32_t n,uint32_t limit) {
    return {p,n,(limit<<6)|1u};
}
static bool NativeOne(void* cfg,Candidate& portal,uint32_t faces,const float* origin,
                      Plane* output,uint32_t& count) {
    auto& s=*work;
    uint32_t countsData[1]{};
    auto planes=Bounded(output,0u,MaxMono);
    auto counts=Bounded(countsData,0u,1u);
    const auto candidates=Bounded(&portal,1u,1u);
    const auto signs=Bounded(s.signedFace,faces,MaxFaces);
    std::memcpy(s.culler+4,&cfg,sizeof cfg);
    std::memcpy(s.culler+0x48,&candidates,sizeof candidates);
    std::memcpy(s.culler+0x54,&signs,sizeof signs);
    Game<Build>(profile->build)(s.culler,&planes,&counts,origin,nullptr);
    if(planes.data!=output || counts.data!=countsData || counts.size!=1
        || planes.size<4 || planes.size>MaxMono || countsData[0]!=planes.size)return false;
    for(uint32_t i=0;i<planes.size;++i)if(!geometry::ValidPlane(output[i]))return false;
    count=planes.size;return true;
}
template<class T> static T* Extend(Vec<T>* v,uint32_t n,uint32_t rva) {
    T* tail=v->data ? v->data+v->size : nullptr;
    return static_cast<T*>(Game<Append>(rva)(v,tail,n));
}
struct SourceCursor {
    uint8_t* bytes;
    size_t cursor,limit;
    bool match;
    bool Take(const void* data,size_t n) {
        if(n>limit-cursor || (n && !data))return false;
        if(n) {
            if(match){if(std::memcmp(bytes+cursor,data,n))return false;}
            else std::memcpy(bytes+cursor,data,n);
        }
        cursor+=n;return true;
    }
    template<class T> bool Item(const T& v){return Take(&v,sizeof v);}
};
static bool SourcesEqualOrStore(void* self,void* cfg,const Vec<Candidate>& world,
                                bool compare) {
    auto& k=work->cache;
    SourceCursor stream{k.source,0,compare ? k.sourceBytes : MaxSourceBytes,compare};
    if(!cfg || !world.data || !world.size || world.size>MaxCandidates
        || !stream.Item(self) || !stream.Item(cfg) || !stream.Take(eye->origin,sizeof eye->origin)
        || !stream.Take(static_cast<const uint8_t*>(cfg)+0x410,8)
        || !stream.Item(world.size) || !stream.Take(world.data,size_t(world.size)*sizeof(Candidate)))return false;
    for(unsigned i=0;i<world.size;++i) {
        const auto* r=world.data[i].record;
        if(!r || !stream.Take(r,0x2c))return false;
        const auto* asset=Game<Resolve>(profile->resolve)(Game<void*>(profile->registry),r+0x18);
        if(!asset || !stream.Item(asset))return false;
        const auto faces=Read<Vec<Plane>>(asset,4);
        const auto edges=Read<Vec<uint32_t[4]>>(asset,0x10);
        const float* vertices=Read<const float*>(asset,0x1c);
        if(!stream.Item(faces) || !stream.Item(edges) || !stream.Item(vertices))return false;
        if(!faces.size || faces.size>MaxFaces || edges.size<3 || edges.size>MaxEdges
            || !faces.data || !edges.data || !vertices)continue;
        if(!stream.Take(faces.data,faces.size*sizeof(Plane))
           || !stream.Take(edges.data,edges.size*4u*sizeof(uint32_t)))return false;
        uint32_t highest=0;
        for(unsigned e=0;e<edges.size;++e) {
            if(edges.data[e][2]>highest)highest=edges.data[e][2];
            if(edges.data[e][3]>highest)highest=edges.data[e][3];
        }
        // Only endpoints referenced by the native edge table are read.
        if(highest>=4096 || highest>=Read<uint32_t>(asset,0x20)
             || !stream.Take(vertices,(highest+1)*3u*sizeof(float)))return false;
    }
    if(compare)return stream.cursor==k.sourceBytes;
    k.sourceBytes=stream.cursor;return true;
}
static bool Replay(Vec<Plane>* out,Vec<uint32_t>* counts) {
    auto& k=work->cache;
    if(!k.count || !k.planes || k.count>MaxCandidates || k.planes>MaxBudget)return false;
    auto* p=Extend(out,k.planes,profile->appendPlanes);
    if(!p){out->size=0;return false;}
    auto* c=Extend(counts,k.count,profile->appendCounts);
    if(!c){out->size=counts->size=0;return false;}
    std::memcpy(p,k.output,k.planes*sizeof(Plane));std::memcpy(c,k.group,k.count*sizeof(uint32_t));
    _mm_setcsr(_mm_getcsr()|k.savedFlags);
    return true;
}

static bool PublishGroup(Vec<Plane>* planes,Vec<uint32_t>* counts,const Plane* group,unsigned size) {
    const auto oldPlanes=planes->size,oldCounts=counts->size;
    auto* p=Extend(planes,size,profile->appendPlanes);
    if(!p){planes->size=oldPlanes;return false;}
    auto* c=Extend(counts,1,profile->appendCounts);
    if(!c){planes->size=oldPlanes;counts->size=oldCounts;return false;}
    std::memcpy(p,group,size*sizeof(Plane));*c=size;return true;
}
static void __fastcall Generate(void* self,void*,Vec<Plane>* out,Vec<uint32_t>* counts,
                                const float* origin,const float* direction) {
    if(!OnRenderThread() || !self || binocularGateObject!=self) {
        Game<Build>(profile->build)(self,out,counts,origin,direction);return;
    }
    if(!out || !counts)return;
    out->size=counts->size=0;
    if(!MatchesEye(self) || direction || !work)return;
    eye->built=true;
    auto* cfg=Read<void*>(self,4);
    const auto gathered=Read<Vec<Candidate>>(self,0x48);
    if(!cfg || !gathered.data || !gathered.size || gathered.size>MaxCandidates)return;
    const unsigned budget=Read<uint32_t>(cfg,0x410);
    if(!budget || budget>MaxBudget || Read<uint32_t>(cfg,0x414)!=0)return;

    auto& s=*work;auto& cache=s.cache;
    const auto fp=_mm_getcsr();
    const bool masked=(fp&0x1f80)==0x1f80;
    if(eye->index==1 && masked && cache.valid && cache.frame==g_frame && cache.owner==self
        && cache.thread==GetCurrentThreadId() && cache.mxcsr==(fp&~0x3fu)
        && SourcesEqualOrStore(self,cfg,gathered,true) && Replay(out,counts)) {
        cache.valid=false;return;
    }
    bool remember=false;
    if(eye->index==0){
        cache.valid=false;
        remember=masked && SourcesEqualOrStore(self,cfg,gathered,false);
    }
    std::memcpy(s.list,gathered.data,gathered.size*sizeof(Candidate));
    Game<Sort>(profile->sort)(s.list,s.list+gathered.size,gathered.size,0);
    unsigned spent[2]{};
    for(unsigned i=0;i<gathered.size && spent[0]<budget && spent[1]<budget;++i) {
        auto& rec=s.list[i];
        if(!rec.record || !std::isfinite(rec.priority))continue;
        const auto* asset=Game<Resolve>(profile->resolve)(Game<void*>(profile->registry),rec.record+0x18);
        if(!asset)continue;
        const auto faces=Read<Vec<Plane>>(asset,4);
        const auto edges=Read<Vec<geometry::Edge>>(asset,0x10);
        if(!faces.size || faces.size>MaxFaces || edges.size<3 || edges.size>MaxEdges
           || !faces.data || !edges.data || !Read<void*>(asset,0x1c))continue;
        uint32_t nl=0,nr=0;
        const bool left=NativeOne(cfg,rec,faces.size,eye->origin[0],s.mono[0],nl);
        const bool right=NativeOne(cfg,rec,faces.size,eye->origin[1],s.mono[1],nr);
        spent[0]+=nl;spent[1]+=nr;
        if(!left || !right)continue;
        const auto joined=geometry::BuildStereoVolume(faces.data,faces.size,edges.data,edges.size,
            eye->origin,s.mono[0],nl,s.mono[1],nr,s.merged);
        if(!joined)continue;
        if(joined>budget-out->size || !PublishGroup(out,counts,s.merged,joined))break;
    }
    if(remember && counts->size && counts->size<=MaxCandidates && out->size && out->size<=MaxBudget
        && SourcesEqualOrStore(self,cfg,gathered,true)) {
        cache.frame=g_frame;cache.owner=self;cache.thread=GetCurrentThreadId();
        cache.mxcsr=fp&~0x3fu;cache.savedFlags=_mm_getcsr()&0x3fu;
        cache.planes=out->size;cache.count=counts->size;
        std::memcpy(cache.output,out->data,out->size*sizeof(Plane));
        std::memcpy(cache.group,counts->data,counts->size*sizeof(uint32_t));
        cache.valid=true;
    }
}
// Called during the renderer's startup hook installation. Validate all sites
// and obtain all page permissions before changing the first instruction.
static bool Install() {
    if(installed)return true;
    if(!g_base || !gameaddr::Verified())return false;
    const int edition=gameaddr::Detect();
    const auto* selected=abi::Select(edition==gameaddr::GOG ? abi::Edition::GOG :
        edition==gameaddr::Steam ? abi::Edition::Steam : abi::Edition::Unknown);
    if(!selected || !abi::VerifiedSites(Game<const uint8_t*>(0),selected->imageSize,
                                        uint32_t(g_base),*selected))return false;
    void* const hooks[]={(void*)&PrimarySetup,(void*)&PrimaryRun,(void*)&Generate,
                         (void*)&SetupGate,(void*)&RunGate};
    constexpr size_t N=sizeof abi::Sites/sizeof *abi::Sites;
    struct Page {uintptr_t base=0;DWORD old=0;};
    Page pages[N];unsigned pageCount=0;
    SYSTEM_INFO info{};GetSystemInfo(&info);
    const uintptr_t pageSize=info.dwPageSize;
    if(!pageSize)return false;
    for(const auto& site:abi::Sites) {
        const auto pc=g_base+site.at.Get(*selected);
        const auto base=(pc/pageSize)*pageSize;
        if((pc+abi::PatchSize(site)-1)/pageSize!=pc/pageSize)return false;
        unsigned i=0;for(;i<pageCount;++i)if(pages[i].base==base)break;
        if(i==pageCount)pages[pageCount++].base=base;
    }
    unsigned writable=0;
    for(;writable<pageCount;++writable)
        if(!VirtualProtect(reinterpret_cast<void*>(pages[writable].base),pageSize,
                           PAGE_EXECUTE_READWRITE,&pages[writable].old))break;
    const bool ready=writable==pageCount;
    if(ready) {
        profile=selected;
        uint8_t before[N][6]{};
        for(unsigned i=0;i<N;++i) {
            const auto& site=abi::Sites[i];auto* at=Game<uint8_t*>(site.at.Get(*selected));
            const auto size=abi::PatchSize(site);
            const int32_t delta=int32_t(uintptr_t(hooks[unsigned(site.hook)])-uintptr_t(at+5));
            std::memcpy(before[i],at,size);
            at[0]=0xe8;std::memcpy(at+1,&delta,4);
            if(size==6)at[5]=0x90;
        }
        installed=FlushInstructionCache(GetCurrentProcess(),nullptr,0)!=0;
        if(!installed){
            for(unsigned i=0;i<N;++i) {
                const auto& site=abi::Sites[i];
                std::memcpy(Game<uint8_t*>(site.at.Get(*selected)),before[i],abi::PatchSize(site));
            }
            FlushInstructionCache(GetCurrentProcess(),nullptr,0);
            profile=nullptr;
        }
    }
    while(writable){auto& page=pages[--writable];DWORD ignored;
        VirtualProtect(reinterpret_cast<void*>(page.base),pageSize,page.old,&ignored);}
    return installed;
}
} // namespace binocular_occlusion
