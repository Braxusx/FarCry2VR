#include "common/material_bits.h"

static void InstallMaterialBits() {
    using namespace fc2vr::material_bits;
    if(!gameaddr::Verified())return;
    const bool steam=gameaddr::Detect()==gameaddr::Steam;
    const uintptr_t body=g_base+(steam?kSteamRva:kGogRva);
    uint8_t original[kBodySize],patched[kBodySize];SIZE_T copied=0;
    if(!ReadProcessMemory(GetCurrentProcess(),(void*)body,original,sizeof original,&copied)
        || copied!=sizeof original || !Patch(original,patched,steam)) {
        LOG("material-bits-129: full native body guard failed; original submission retained");return;
    }
    // These three regions fit in one page in both exact-image profiles. This
    // runs during startup before the renderer jobs, never during submission.
    const uintptr_t first=body+kRegions[0].begin;
    const SIZE_T span=kRegions[2].success-kRegions[0].begin;
    DWORD protection=0;
    if(!VirtualProtect((void*)first,span,PAGE_EXECUTE_READWRITE,&protection))return;
    for(const auto& r:kRegions)
        memcpy((void*)(body+r.begin),patched+r.begin,r.success-r.begin);
    DWORD unused;VirtualProtect((void*)first,span,protection,&unused);
    FlushInstructionCache(GetCurrentProcess(),(void*)first,span);
    LOG("material-bits-129: %s native material mask tests installed; callbacks/refcounts/dirty updates unchanged",gameaddr::Name());
}
