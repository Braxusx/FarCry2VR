#pragma once
#include <array>
#include <cstdint>
#include <cstddef>
#include <cstring>
namespace fc2vr::physical_scope {
struct ProviderIdentity {
    uintptr_t provider=0,object=0,slot=0;
    unsigned bit=0,size=0;
    bool operator==(const ProviderIdentity& other) const {
        return provider==other.provider && object==other.object && slot==other.slot
            && bit==other.bit && size==other.size;
    }
};
// Only render-provider copies are leased. The caller validates native pointers
// and marks GPU data dirty; this class owns exact snapshot/repopulation rules.
template<size_t Capacity>struct ProviderLease {
    ProviderIdentity identity{};
    std::array<uint8_t,Capacity> original{},masked{};
    bool CanRestore(const ProviderIdentity& current,const void* data) const {
        return identity.provider && identity==current && data && identity.size<=Capacity
            && !std::memcmp(data,masked.data(),identity.size);
    }
    bool Mask(const ProviderIdentity& current,void* data) {
        if(!current.provider || !current.object || !current.slot || current.bit>=64
            || !current.size || current.size>Capacity || !data)return false;
        // A repeated callback without a native refill still sees our mask.
        // Preserve the original instead of saving those zero matrices over it.
        if(CanRestore(current,data))return true;
        identity=current;std::memcpy(original.data(),data,current.size);
        std::memset(masked.data(),0,current.size);
        if(current.size==64){const float one=1;std::memcpy(masked.data()+60,&one,4);}
        std::memcpy(data,masked.data(),current.size);return true;
    }
    bool Restore(const ProviderIdentity& current,void* data) {
        if(!CanRestore(current,data))return false;
        std::memcpy(data,original.data(),identity.size);identity={};return true;
    }
};
}
