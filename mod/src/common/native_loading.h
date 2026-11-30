#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace fc2vr::presentation {
// Exact GOG/Steam CLoadingScreen observation. Its virtual IsActive reads +20;
// Show sets that byte and Hide clears it before optional worker teardown. The
// input action map and generic threaded-loading count are separate signals.
// The caller supplies addresses only after exact-image and code/vtable guards.
template<class Reader>
std::uint32_t ReadActiveLoadingOwner(Reader read,std::uint32_t global,std::uint32_t vtable) {
    if(!global || global>UINT32_MAX-3 || !vtable) return 0;
    std::uint32_t owner=0;
    if(!read(global,&owner,sizeof owner) || !owner || owner>UINT32_MAX-0x20) return 0;
    unsigned char first[0x21]{},second[0x21]{};
    if(!read(owner,first,sizeof first)) return 0;
    std::uint32_t type=0;std::memcpy(&type,first,sizeof type);
    if(type!=vtable || first[0x20]!=1) return 0;
    // Native destruction changes the class vtable before freeing the object.
    // A repeated bounded snapshot also rejects a concurrent Hide or replacement.
    std::uint32_t confirm=0;
    if(!read(owner,second,sizeof second) || !read(global,&confirm,sizeof confirm)) return 0;
    std::memcpy(&type,second,sizeof type);
    return confirm==owner && type==vtable && second[0x20]==1 ? owner : 0;
}
}
