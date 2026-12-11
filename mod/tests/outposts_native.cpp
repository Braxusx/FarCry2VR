// Actual retail filter/erase and production entry-hook forwarding. The DLL is
// mapped without initialization. Only lookup and the heavy Die body are mocked;
// no game is started and no on-disk engine bytes or saves are written.
#include "outposts_native.h"
#include "outpost_engine_profile.h"
#include "common/outpost_catalog.h"
#include <algorithm>
#include <array>
#include <cassert>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <vector>

void LogWrite(const char* f,...){va_list a;va_start(a,f);std::vprintf(f,a);va_end(a);std::puts("");}
volatile bool g_diagLog=false;
namespace outpost_content {void Configure(HMODULE) {}}

namespace {
uintptr_t base=0;
const outpost_engine::Profile* profile=nullptr;
bool partial=false;
unsigned patchCalls=0,nativeDead=0,suppressed=0;
uintptr_t sentinel=0x24681350,found=0x13572460;
unsigned destroyed[8]{};
std::vector<uint64_t> spawned,deaths,asked;
namespace catalog = fc2vr::outposts::catalog;
constexpr uint32_t TestSector=2438;
constexpr uint8_t Eligible=0x1f;
constexpr uint64_t ids[]={
    catalog::kGuards[5].entityId,catalog::kGuards[6].entityId,catalog::kGuards[7].entityId,
    catalog::kGuards[8].entityId,catalog::kGuards[9].entityId,
    catalog::kGuards[0].entityId, // Known guard, different sector.
    2054324264221284349ull,      // Excluded mission layer from the donor roster.
    0x1234000000000007ull         // Unrelated authored actor.
};
unsigned Index(uint64_t id) {
    auto it=std::find(std::begin(ids),std::end(ids),id);
    assert(it!=std::end(ids));
    return unsigned(it-std::begin(ids));
}
bool enabled=true;
bool Enabled(){return enabled;}
struct Node {uintptr_t* table;uint32_t refs,number;};
struct Entry {uint64_t id;uint32_t raw;Node* owned;};
struct Vector {Entry* entries;uint32_t count,capacity;};
alignas(4) std::array<uint8_t,0xe0> world{};
alignas(4) std::array<uint8_t,0x30> entity{};
alignas(4) std::array<uint8_t,0x10> handle{};
alignas(4) std::array<uint8_t,0x10> component{};
unsigned dieCalls=0;bool destroyOwner=false,changeWorld=false;
const uint32_t* expectedReason=nullptr;uint32_t expectedLow=0,expectedHigh=0;
template<class T,size_t N> void Put(std::array<uint8_t,N>& bytes,size_t at,T value){assert(at+sizeof value<=N);std::memcpy(bytes.data()+at,&value,sizeof value);}
void SetWorld(const char* name="world1") {
    world={};std::memcpy(world.data()+0xc8,name,std::strlen(name)+1);
    Put(world,0xd8,uint32_t(std::strlen(name)));Put(world,0xdc,15u);
}
void InitOwner(uint64_t id) {
    entity={};handle={};component={};
    Put(component,8,reinterpret_cast<uintptr_t>(handle.data()));
    Put(handle,0,id);Put(handle,8,1u);Put(handle,12,reinterpret_cast<uintptr_t>(entity.data()));
    Put(entity,8,id);Put(entity,0x2c,reinterpret_cast<uintptr_t>(handle.data()));
}
void __fastcall Destroy(Node* n,void*){assert(!n->refs && n->number<8);++destroyed[n->number];}
uintptr_t* __fastcall Lookup(void*,void*,uintptr_t* output,const uint64_t* id) {
    *output=nativeDead&(1u<<Index(*id))?found:sentinel;return output;
}
void __fastcall OriginalDie(void* p,void*,const uint32_t* reason,uint32_t low,uint32_t high) {
    assert(p==component.data() || p==reinterpret_cast<void*>(1));
    assert(reason==expectedReason && low==expectedLow && high==expectedHigh);
    ++dieCalls;
    assert(deaths.empty()); // callback must run after native dispatch.
    if(destroyOwner){component={};entity={};handle={};}
    if(changeWorld)SetWorld("world2");
}
bool Suppress(int world,uint64_t id){assert(enabled && world==1);asked.push_back(id);return suppressed&(1u<<Index(id));}
void Spawning(int world,uint64_t id){assert(enabled && world==1);spawned.push_back(id);}
void Died(int world,uint64_t id){assert(enabled && world==1 && dieCalls);deaths.push_back(id);}
void Jump(uintptr_t target,void* fn,size_t n) {
    DWORD protect=0;assert(VirtualProtect(reinterpret_cast<void*>(target),n,PAGE_EXECUTE_READWRITE,&protect));
    uint8_t bytes[16];assert(n<=sizeof bytes);std::memset(bytes,0x90,n);bytes[0]=0xe9;
    const int32_t delta=int32_t(reinterpret_cast<uintptr_t>(fn)-(target+5));std::memcpy(bytes+1,&delta,4);
    std::memcpy(reinterpret_cast<void*>(target),bytes,n);FlushInstructionCache(GetCurrentProcess(),reinterpret_cast<void*>(target),n);
    DWORD unused;assert(VirtualProtect(reinterpret_cast<void*>(target),n,protect,&unused));
}
bool Patch(uintptr_t target,const uint8_t* expected,size_t n,void* hook,void** original) {
    ++patchCalls;assert(std::memcmp(reinterpret_cast<void*>(target),expected,n)==0);
    if(partial && target==base+profile->death)return false;
    auto* trampoline=static_cast<uint8_t*>(VirtualAlloc(nullptr,64,MEM_COMMIT|MEM_RESERVE,PAGE_EXECUTE_READWRITE));assert(trampoline);
    std::memcpy(trampoline,expected,n);trampoline[n]=0xe9;
    // Execute the real relocated Die prologue too, replacing only its heavy
    // remainder; Filter continues through its complete native body.
    const uintptr_t resume=target==base+profile->death?reinterpret_cast<uintptr_t>(&OriginalDie):target+n;
    const int32_t delta=int32_t(resume-(reinterpret_cast<uintptr_t>(trampoline)+n+5));std::memcpy(trampoline+n+1,&delta,4);
    FlushInstructionCache(GetCurrentProcess(),trampoline,n+5);*original=trampoline;
    Jump(target,hook,n);return true;
}
void ChangeByte(uintptr_t at,uint8_t value) {
    DWORD protect=0;assert(VirtualProtect(reinterpret_cast<void*>(at),1,PAGE_EXECUTE_READWRITE,&protect));
    *reinterpret_cast<uint8_t*>(at)=value;DWORD unused;assert(VirtualProtect(reinterpret_cast<void*>(at),1,protect,&unused));
}
}
int wmain(int argc,wchar_t** argv) {
    assert(argc>=2);partial=argc>2 && !std::wcscmp(argv[2],L"--partial");
    // Reserve the preferred base in the relocation test, forcing a real ASLR
    // relocation of all guarded immediates and of the stolen Die instruction.
    void* reserve=nullptr;
    if(argc>2 && !std::wcscmp(argv[2],L"--relocated"))reserve=VirtualAlloc(reinterpret_cast<void*>(0x10000000),0x192a000,MEM_RESERVE,PAGE_NOACCESS);
    const auto module=LoadLibraryExW(argv[1],nullptr,DONT_RESOLVE_DLL_REFERENCES);assert(module);
    base=reinterpret_cast<uintptr_t>(module);if(reserve)assert(base!=0x10000000);
    profile=gameaddr::Detect()==gameaddr::Steam ? &outpost_engine::Steam : &outpost_engine::Gog;
    const outposts_native::Callbacks callbacks{&Suppress,&Spawning,&Died,&Enabled};
    assert(!outposts_native::Ready() && !outposts_native::QueryWorld());
    if(argc>2 && !std::wcscmp(argv[2],L"--unsupported")) {
        assert(!outposts_native::Install(module,callbacks,&Patch));
        assert(patchCalls==0 && !outposts_native::Ready());
        std::puts("Unsupported retail image remained stock");
        return 0;
    }
    // A guard mismatch rejects the whole installation without touching entries.
    auto* guard=reinterpret_cast<uint8_t*>(base+profile->At(0x529d80,0x537d10));const auto saved=*guard;
    ChangeByte(reinterpret_cast<uintptr_t>(guard),saved^1);assert(!outposts_native::Install(module,callbacks,&Patch));
    assert(!patchCalls && !outposts_native::Ready());ChangeByte(reinterpret_cast<uintptr_t>(guard),saved);
    const bool installed=outposts_native::Install(module,callbacks,&Patch);
    assert(installed==!partial && patchCalls==2 && outposts_native::Ready()==!partial);
    if(!partial)assert(outposts_native::Install(module,callbacks,&Patch) && patchCalls==2);
    Jump(base+profile->At(0x559da0,0x540190),reinterpret_cast<void*>(&Lookup),5);
    auto* worldSlot=reinterpret_cast<uintptr_t*>(base+profile->world);const auto oldSlot=*worldSlot;
    *worldSlot=reinterpret_cast<uintptr_t>(world.data());SetWorld();
    if(!partial) {
        assert(outposts_native::QueryWorld()==1);SetWorld("world2");assert(outposts_native::QueryWorld()==2);
        SetWorld("tmpla");assert(!outposts_native::QueryWorld());SetWorld();
        Put(world,0xd8,7u);assert(!outposts_native::QueryWorld());SetWorld();
        Put(world,0xdc,5u);assert(!outposts_native::QueryWorld());SetWorld();
        world[0xce]='x';assert(!outposts_native::QueryWorld());SetWorld();
        const char external[]="world2";Put(world,0xc8,reinterpret_cast<uintptr_t>(external));Put(world,0xdc,31u);
        assert(outposts_native::QueryWorld()==2);Put(world,0xc8,uintptr_t(1));assert(!outposts_native::QueryWorld());SetWorld();
    }
    using Filter=void(__fastcall*)(void*,void*,uint32_t,Vector*);
    const auto filter=reinterpret_cast<Filter>(base+profile->filter);
    uintptr_t table[2]{0,reinterpret_cast<uintptr_t>(&Destroy)};
    unsigned cases=0;
    for(nativeDead=0;nativeDead<16;++nativeDead)for(suppressed=0;suppressed<256;++suppressed) {
        asked.clear();spawned.clear();std::array<Node,8> nodes{};std::array<Entry,8> entries{};
        for(unsigned i=0;i<8;++i){nodes[i]={table,1,i};entries[i]={ids[i],0x99990000u+i,&nodes[i]};destroyed[i]=0;}
        Vector vector{entries.data(),8,8};alignas(4) std::array<uint8_t,0x90> limiter{};
        Put(limiter,0x80,sentinel);Put(limiter,0x84,nativeDead?1u:0u);
        filter(limiter.data(),nullptr,TestSector,&vector);
        unsigned kept=0;std::vector<uint64_t> expectedAsked,expectedSpawn;
        for(unsigned i=0;i<8;++i) {
            const bool removed=(nativeDead|(partial?0:(Eligible&suppressed)))&(1u<<i);
            assert(nodes[i].refs==unsigned(!removed) && destroyed[i]==unsigned(removed));
            if(!removed){assert(entries[kept].id==ids[i] && entries[kept].raw==0x99990000u+i);++kept;}
        }
        for(unsigned i=8;i--;)if(!(nativeDead&(1u<<i)) && !partial && (Eligible&(1u<<i))){expectedAsked.push_back(ids[i]);if(!(suppressed&(1u<<i)))expectedSpawn.push_back(ids[i]);}
        assert(vector.count==kept && vector.capacity==8 && vector.entries==entries.data());
        assert(asked==expectedAsked && spawned==expectedSpawn);++cases;
    }
    if(!partial) {
        // Unsupported worlds never suppress anything, even with a valid roster
        // ID and a policy callback that would request suppression.
        SetWorld("tmpla");nativeDead=0;suppressed=255;asked.clear();spawned.clear();
        Node node{table,1,0};Entry entry{ids[0],0,&node};Vector one{&entry,1,1};
        alignas(4) std::array<uint8_t,0x90> limiter{};
        filter(limiter.data(),nullptr,TestSector,&one);
        assert(one.count==1 && node.refs==1 && asked.empty() && spawned.empty());SetWorld();
        filter(limiter.data(),nullptr,TestSector+1,&one);
        assert(one.count==1 && node.refs==1 && asked.empty() && spawned.empty());
        enabled=false;
        filter(limiter.data(),nullptr,TestSector,&one);
        assert(one.count==1 && node.refs==1 && asked.empty() && spawned.empty());
        enabled=true;
        SetWorld("world2");
        filter(limiter.data(),nullptr,TestSector,&one);
        assert(one.count==1 && node.refs==1 && asked.empty() && spawned.empty());SetWorld();
        using Die=void(__fastcall*)(void*,void*,const uint32_t*,uint32_t,uint32_t);
        const auto die=reinterpret_cast<Die>(base+profile->death);uint32_t reason=0x12345678;
        expectedReason=&reason;expectedLow=0x76543210;expectedHigh=0xfedcba98;
        InitOwner(ids[3]);destroyOwner=true;die(component.data(),nullptr,&reason,expectedLow,expectedHigh);
        assert(dieCalls==1 && deaths==std::vector<uint64_t>{ids[3]});
        deaths.clear();destroyOwner=false;die(reinterpret_cast<void*>(1),nullptr,&reason,expectedLow,expectedHigh);assert(dieCalls==2 && deaths.empty());
        InitOwner(ids[3]);Put(entity,8,ids[4]);die(component.data(),nullptr,&reason,expectedLow,expectedHigh);assert(dieCalls==3 && deaths.empty());
        InitOwner(ids[3]);changeWorld=true;die(component.data(),nullptr,&reason,expectedLow,expectedHigh);assert(dieCalls==4 && deaths.empty());changeWorld=false;
        InitOwner(ids[3]);SetWorld("tmpla");die(component.data(),nullptr,&reason,expectedLow,expectedHigh);assert(dieCalls==5 && deaths.empty());
        enabled=false;SetWorld();die(component.data(),nullptr,&reason,expectedLow,expectedHigh);assert(dieCalls==6 && deaths.empty());
    }
    *worldSlot=oldSlot;
    std::printf("Production adapter passed %u actual native filter cases; partial=%d relocated=%d. %s\n",cases,int(partial),base!=0x10000000,
        partial?"Partial installation remained passthrough with all callbacks disabled.":"Death forwarding, bounded world identity and fail-open guards passed.");
}
