#include "common/physical_scope_capture.h"
#include <cassert>
#include <cstdio>
using namespace fc2vr::physical_scope;
int main(){
    std::array<uint8_t,48*48> buffer;
    for(unsigned i=0;i<buffer.size();++i)buffer[i]=uint8_t(i*17+3);
    const auto first=buffer;ProviderIdentity id{0x1000,0x2000,0x3000,7,64};
    ProviderLease<48*48> lease;
    assert(lease.Mask(id,buffer.data()));
    for(unsigned i=0;i<60;++i)assert(buffer[i]==0);
    float one=0;std::memcpy(&one,buffer.data()+60,4);assert(one==1);
    for(int i=0;i<100;++i)assert(lease.Mask(id,buffer.data()));
    assert(lease.Restore(id,buffer.data())&&buffer==first); // repeated masks preserve the original
    assert(!lease.Restore(id,buffer.data()));
    assert(lease.Mask(id,buffer.data()));
    for(unsigned i=0;i<64;++i)buffer[i]=uint8_t(i+97);const auto second=buffer;
    assert(lease.Mask(id,buffer.data()));assert(lease.Mask(id,buffer.data()));
    assert(lease.Restore(id,buffer.data())&&buffer==second); // a native refill becomes the latest baseline
    assert(lease.Mask(id,buffer.data()));buffer[12]=71;const auto external=buffer;
    assert(!lease.Restore(id,buffer.data())&&buffer==external); // later native/external write wins
    for(int field=0;field<5;++field){
        buffer=first;lease={};assert(lease.Mask(id,buffer.data()));auto changed=id;
        if(field==0)++changed.provider;if(field==1)++changed.object;if(field==2)++changed.slot;
        if(field==3)++changed.bit;if(field==4)--changed.size;
        const auto masked=buffer;assert(!lease.Restore(changed,buffer.data())&&buffer==masked);
    }
    buffer=first;lease={};id.size=48*48;
    assert(lease.Mask(id,buffer.data()));for(auto b:buffer)assert(b==0);
    assert(lease.Mask(id,buffer.data()));assert(lease.Restore(id,buffer.data())&&buffer==first);
    // Same address reused for a different native provider during capture gets a
    // new baseline; the old identity can never restore over the replacement.
    assert(lease.Mask(id,buffer.data()));auto replacement=id;++replacement.object;buffer=second;
    assert(lease.Mask(replacement,buffer.data()));assert(!lease.Restore(id,buffer.data()));
    assert(lease.Restore(replacement,buffer.data())&&buffer==second);
    auto invalid=id;invalid.size=48*48+1;assert(!lease.Mask(invalid,buffer.data())&&buffer==second);
    invalid=id;invalid.bit=64;assert(!lease.Mask(invalid,buffer.data())&&buffer==second);
    invalid=id;invalid.provider=0;assert(!lease.Mask(invalid,buffer.data())&&buffer==second);
    puts("PASS: capture provider repetition, native refill, external updates, identity/slot reuse, skin/world matrices and exact normal-eye restoration");
}
