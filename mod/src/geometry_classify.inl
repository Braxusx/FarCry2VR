#include "common/geometry_classify.h"
using GeometryClassify_t=int(__cdecl*)(const float*,const float*,uint32_t);
static GeometryClassify_t o_GeometryClassify=nullptr;
static int __cdecl GeometryClassify(const float* query,const float* planes,uint32_t count) {
    return fc2vr::geometry_classify::Dispatch(query,planes,count,o_GeometryClassify);
}
static void InstallGeometryClassify() {
    using namespace fc2vr::geometry_classify;
    // Redirect only the audited call; retain the native function for fallback.
    // Exact image + full live body + call guard reject other builds/patches.
    if(!gameaddr::Verified())return;
    const uintptr_t original=gameaddr::LocalAddress(g_base,0x10000000u+kFunctionRva);
    const uintptr_t site=gameaddr::LocalAddress(g_base,0x10000000u+kCallRva);
    static const uint8_t call[]={0xe8,0xce,0xfd,0xff,0xff};
    uint8_t body[kFunctionSize];SIZE_T copied=0;
    if(!original || !site || !ReadProcessMemory(GetCurrentProcess(),(void*)original,body,sizeof body,&copied)
        || copied!=sizeof body || CodeHash(body,sizeof body)!=kFunctionHash
        || !gameaddr::LocalMatch(g_base,kCallRva,call,sizeof call)) {
        LOG("geometry-132: native classifier guard mismatch; unchanged");return;
    }
    DWORD protection;
    if(!VirtualProtect((void*)site,5,PAGE_EXECUTE_READWRITE,&protection))return;
    o_GeometryClassify=(GeometryClassify_t)original;
    const int32_t displacement=(int32_t)((uintptr_t)&GeometryClassify-(site+5));
    memcpy((void*)(site+1),&displacement,sizeof displacement);
    DWORD unused;VirtualProtect((void*)site,5,protection,&unused);
    FlushInstructionCache(GetCurrentProcess(),(void*)site,5);
    LOG("geometry-132: exact %s classifier installed; scalar bookkeeping; native plane tests and three-state decisions retained",gameaddr::Name());
}
