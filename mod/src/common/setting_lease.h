#pragma once
#include <array>
#include <cstddef>
#include <cstdint>

namespace fc2vr {
// Restore only values still owned by this override. The caller supplies a live,
// validated object; abandoning an old owner never dereferences stale storage.
template<class T,size_t N> struct SettingLease {
    uintptr_t owner=0;
    std::array<T,N> original{},written{};
    bool active=false;
    void Apply(uintptr_t current,T* fields,bool enabled,const std::array<T,N>& replacement) {
        if(owner!=current) {active=false;owner=current;}
        if(!current || !fields) {active=false;return;}
        for(size_t i=0;i<N;++i) {
            if(enabled) {
                if(!active || fields[i]!=written[i]) original[i]=fields[i];
                fields[i]=written[i]=replacement[i];
            } else if(active && fields[i]==written[i]) fields[i]=original[i];
        }
        active=enabled;
    }
};
}
