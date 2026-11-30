#include "common/geometry_jobs.h"
#include "common/geometry_jobs_audit.h"
static fc2vr::geometry_jobs::Native g_geometryJobNative{};
template<bool Clip>
static void __cdecl GeometryJob(uint32_t* count,uint32_t* output,const void* camera,
    const float* position,float scale,uint32_t sphereCount,uint32_t boxCount,
    const fc2vr::geometry_jobs::Record* spheres,const fc2vr::geometry_jobs::Record* boxes,
    float unused,const float* planes,const uint32_t* counts,uint32_t groups,
    uint32_t refine,uint32_t mask) {
    if (visibility_reuse::Try<Clip>(count,output,camera,position,scale,sphereCount,boxCount,
        spheres,boxes,unused,planes,counts,groups,refine,mask,g_geometryJobNative)) return;
    fc2vr::geometry_jobs::Process<Clip>(count,output,camera,position,scale,sphereCount,boxCount,
        spheres,boxes,unused,planes,counts,groups,refine,mask,g_geometryJobNative);
}
static void InstallGeometryJobs() {
    using namespace fc2vr::geometry_jobs;
    if(!gameaddr::Verified() || !o_GeometryClassify)return;
    const bool steam=gameaddr::Detect()==gameaddr::Steam;
    uintptr_t routines[7]{};
    for(unsigned i=0;i<7;++i) {
        const auto& r=kRoutines[i];routines[i]=g_base+(steam?r.steam:r.gog);
        if(i==4)continue; // The retained 126 adapter already redirects this helper's classifier call.
        uint8_t body[684];SIZE_T copied=0;
        if(!ReadProcessMemory(GetCurrentProcess(),(void*)routines[i],body,r.size,&copied) || copied!=r.size) {
            LOG("geometry-jobs-132: body read failed; native jobs retained");return;
        }
        if(r.constant) {
            uint32_t address;memcpy(&address,body+r.constant,4);
            address-=(uint32_t)(g_base-0x10000000u);memcpy(body+r.constant,&address,4);
        }
        if(fc2vr::geometry_classify::CodeHash(body,r.size)!=(steam?r.steamHash:r.gogHash)) {
            LOG("geometry-jobs-132: full-body guard %u failed; native jobs retained",i);return;
        }
    }
    const uintptr_t sites[]={g_base+(steam?0x489a3du:0x47beadu),g_base+(steam?0x489a99u:0x47bf09u)};
    for(unsigned i=0;i<2;++i) {
        uint8_t bytes[8];SIZE_T copied=0;int32_t relative=0;
        if(!ReadProcessMemory(GetCurrentProcess(),(void*)sites[i],bytes,sizeof bytes,&copied) || copied!=sizeof bytes)return;
        memcpy(&relative,bytes+1,4);
        if(bytes[0]!=0xe8 || sites[i]+5+relative!=routines[5+i]
            || memcmp(bytes+5,"\x83\xc4\x3c",3)) {
            LOG("geometry-jobs-132: dispatch guard failed; native jobs retained");return;
        }
    }
    // Both dispatch calls share one page. Obtain protection before either write;
    // the original job bodies/helpers stay intact and all native outputs survive.
    const SIZE_T span=sites[1]+5-sites[0];DWORD protection=0;
    if(!VirtualProtect((void*)sites[0],span,PAGE_EXECUTE_READWRITE,&protection))return;
    g_geometryJobNative={(fc2vr::geometry_classify::Native)routines[0],(Refine)routines[1],
        (Boxes)routines[2],(ClipBox)routines[3]};
    const uintptr_t hooks[]={(uintptr_t)&GeometryJob<false>,(uintptr_t)&GeometryJob<true>};
    for(unsigned i=0;i<2;++i) {
        const int32_t relative=(int32_t)(hooks[i]-(sites[i]+5));
        memcpy((void*)(sites[i]+1),&relative,4);
    }
    DWORD unused;VirtualProtect((void*)sites[0],span,protection,&unused);
    FlushInstructionCache(GetCurrentProcess(),(void*)sites[0],span);
    LOG("geometry-jobs-132: %s object jobs installed; scalar plane bookkeeping; exact masks/range/frustum/refinement/order; worker limits unchanged",gameaddr::Name());
}
