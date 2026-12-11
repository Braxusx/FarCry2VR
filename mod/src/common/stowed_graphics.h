#pragma once
#include <array>
#include <cstddef>
#include <atomic>
#include <cstdint>

namespace fc2vr::stowed_graphics {
// Only the local inventory writer publishes these identities. Attachment
// parent, body bone and exact part transform are rechecked by the renderer.
using List=std::array<uintptr_t,16>;
inline std::atomic<uintptr_t> published[16]{};
inline void Publish(const List& list) {
    for(std::size_t i=0;i<list.size();++i) if(published[i].load(std::memory_order_relaxed)!=list[i])
        published[i].store(list[i],std::memory_order_release);
}
inline bool Contains(const void* graphic) {
    const auto target=reinterpret_cast<uintptr_t>(graphic);
    if(!target)return false;
    for(auto& slot:published) {
        const auto value=slot.load(std::memory_order_acquire);
        if(value==target)return true;
        if(!value)break;
    }
    return false;
}
}
