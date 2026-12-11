// Execute the production detour against the actual retail instruction fragment,
// using only synthetic vehicle objects. No engine startup/game/save writes.
#include "vehicle_durability.h"
#include "vehicle_player.h"
#include <array>
#include <cassert>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <cmath>
#include <limits>
#include <vector>
#include <xmmintrin.h>

static bool steam=false,protectedVehicle=false;
uintptr_t Rva(uintptr_t gog,uintptr_t steamRva){return steam?steamRva:gog;}
void LogWrite(const char* fmt,...){
    char line[1024];va_list a;va_start(a,fmt);std::vsnprintf(line,sizeof line,fmt,a);va_end(a);std::puts(line);
}
volatile bool g_diagLog=false;
static uintptr_t matchedComponent=0;
static bool eligible=true;
static unsigned checks=0;
namespace vehicle_player {
bool MatchesVehiclePhysics(uintptr_t component) {
    ++checks;
    // Force volatile SIMD/x87 use inside the callback. The production midhook
    // must restore these, including status/control, before the native branch.
    __asm__ __volatile__("pxor %%xmm0,%%xmm0\n\tpxor %%xmm1,%%xmm1\n\tfld1\n\tfstp %%st(0)":::"xmm0","xmm1");
    return eligible && component==matchedComponent;
}

}
#include "../src/vehicle_durability.cpp"

struct Code {
    std::vector<uint8_t> bytes;
    void b(uint8_t v){bytes.push_back(v);}
    void d(uintptr_t v){uint32_t x=uint32_t(v);const auto* p=reinterpret_cast<const uint8_t*>(&x);bytes.insert(bytes.end(),p,p+4);}
    void seq(std::initializer_list<uint8_t> x){bytes.insert(bytes.end(),x.begin(),x.end());}
    void* executable()const {
        void* p=VirtualAlloc(nullptr,bytes.size(),MEM_COMMIT|MEM_RESERVE,PAGE_READWRITE);assert(p);
        std::memcpy(p,bytes.data(),bytes.size());DWORD old=0;
        assert(VirtualProtect(p,bytes.size(),PAGE_EXECUTE_READ,&old));FlushInstructionCache(GetCurrentProcess(),p,bytes.size());return p;
    }
};
template<size_t N> struct Block {
    alignas(16) std::array<uint8_t,N> bytes{};
    uintptr_t at()const{return reinterpret_cast<uintptr_t>(bytes.data());}
    template<class T>void put(size_t off,T value){assert(off+sizeof value<=N);std::memcpy(bytes.data()+off,&value,sizeof value);}
    template<class T>T get(size_t off)const{T out{};assert(off+sizeof out<=N);std::memcpy(&out,bytes.data()+off,sizeof out);return out;}
};
struct Snapshot {uint32_t reg[8]{},flags=0;alignas(16)uint8_t fx[512]{};};
static Snapshot before{},after{};
static Block<0x110> component;
static Block<0x84> part;
static Block<0x60> stimulus;
alignas(16) static uint32_t xmm[8][4];
static float input=0,seenDamage=0;
static uintptr_t moduleBase=0;
static void* installed=nullptr;
static unsigned patchCalls=0;
static bool failPatch=false;

void SnapshotCode(Code& c,Snapshot& out) {
    // MOV, PUSHF/POP and FXSAVE do not change arithmetic flags or GPRs.
    for(unsigned reg=0;reg<8;++reg){c.seq({0x89,uint8_t(0x05|(reg<<3))});c.d(reinterpret_cast<uintptr_t>(&out.reg[reg]));}
    c.seq({0x9c,0x8f,0x05});c.d(reinterpret_cast<uintptr_t>(&out.flags));
    c.seq({0x0f,0xae,0x05});c.d(reinterpret_cast<uintptr_t>(out.fx));
}
void* Continuation() {
    Code c;SnapshotCode(c,after);
    const size_t nativeAt=c.bytes.size();
    auto* first=reinterpret_cast<uint8_t*>(moduleBase+Rva(0x6a50c,0x6adbc));
    c.bytes.insert(c.bytes.end(),first,first+(0x6a55b-0x6a50c));
    // Capture the only edited stack field without disturbing the native result.
    c.seq({0x8b,0x44,0x24,0x60,0xa3});c.d(reinterpret_cast<uintptr_t>(&seenDamage));
    c.seq({0x81,0xc4});c.d(0x90);c.seq({0x61,0x9d,0xc3});
    auto* output=static_cast<uint8_t*>(VirtualAlloc(nullptr,c.bytes.size(),MEM_COMMIT|MEM_RESERVE,PAGE_READWRITE));assert(output);
    std::memcpy(output,c.bytes.data(),c.bytes.size());
    // The one relative call in the copied fragment targets the actual native
    // ApplyHealthDamage implementation: arithmetic only on our fake component.
    const size_t displacement=nativeAt+(0x6a556-0x6a50c)+1;
    const int32_t delta=int32_t((moduleBase+Rva(0x669a0,0x67170))-(reinterpret_cast<uintptr_t>(output)+displacement+4));
    std::memcpy(output+displacement,&delta,4);DWORD old=0;
    assert(VirtualProtect(output,c.bytes.size(),PAGE_EXECUTE_READ,&old));FlushInstructionCache(GetCurrentProcess(),output,c.bytes.size());return output;
}
bool Patch(uintptr_t address,const uint8_t* expected,size_t size,void* hook,void** original) {
    ++patchCalls;assert(address==moduleBase+Rva(0x6a50c,0x6adbc) && size==6 && !std::memcmp(reinterpret_cast<void*>(address),expected,size));
    if(failPatch)return false;
    installed=hook;*original=Continuation();return true;
}
using Harness=void(__cdecl*)();
Harness MakeHarness() {
    Code c;c.seq({0x9c,0x60,0x81,0xec});c.d(0x90);
    c.seq({0xa1});c.d(reinterpret_cast<uintptr_t>(&input));c.seq({0x89,0x44,0x24,0x60});
    c.seq({0xc6,0x44,0x24,0x17,0x01}); // native conditional engine-part flag
    c.b(0xbb);c.d(component.at());c.b(0xbe);c.d(stimulus.at());c.b(0xbf);c.d(part.at());
    c.b(0xb8);c.d(0x12345679);c.b(0xb9);c.d(0x98765432);c.b(0xba);c.d(7);c.b(0xbd);c.d(0x12349876);
    for(unsigned i=0;i<8;++i){c.seq({0x0f,0x28,uint8_t(0x05|(i<<3))});c.d(reinterpret_cast<uintptr_t>(xmm[i]));}
    c.seq({0x39,0x56,0x48}); // native CMP stimulus type,7: ZF must survive
    SnapshotCode(c,before);
    c.seq({0xff,0x25});c.d(reinterpret_cast<uintptr_t>(&installed));
    return reinterpret_cast<Harness>(c.executable());
}
bool SameBits(float a,float b){return !std::memcmp(&a,&b,4);}
void Run(Harness run,float amount,bool boost,int stimType=1,int partType=1,float upgrade=.75f) {
    component.bytes.fill(0);part.bytes.fill(0);stimulus.bytes.fill(0);
    component.put<float>(0x88,200);component.put<float>(0x8c,200);component.put<float>(0x90,1);component.put<float>(0x94,upgrade);
    component.put<float>(0xb0,.66f);component.put<float>(0xb4,.33f);
    component.bytes[0x102]=component.bytes[0x106]=1;
    part.put<float>(0x6c,120);part.put<int>(0x7c,partType);stimulus.put<int>(0x48,stimType);
    input=amount;eligible=boost;before={};after={};run();
    assert(!std::memcmp(before.reg,after.reg,sizeof before.reg) && before.flags==after.flags);
    assert(!std::memcmp(before.fx,after.fx,sizeof before.fx));
    const bool scale=boost && InterlockedCompareExchange(&vehicle_durability::enabled,0,0) && std::isfinite(amount) && amount>0;
    const float expected=scale?amount*(2.f/3.f):amount;
    assert(SameBits(seenDamage,expected));
    if(std::isfinite(expected)) {
        const float expectedPart=stimType==7?120.f:120.f-expected*upgrade;
        const float expectedHealth=!protectedVehicle && (partType==1 || partType==2)?std::max(0.f,200.f-expected*upgrade):200.f;
        assert(std::fabs(part.get<float>(0x6c)-expectedPart)<.0001f);
        assert(std::fabs(component.get<float>(0x8c)-expectedHealth)<.0001f);
        assert(std::fabs(component.get<float>(0x90)-(partType==1||partType==2?std::min(1.f,expectedHealth/200.f):1.f))<.0001f);
    }
}
int wmain(int argc,wchar_t** argv) {
    assert(argc>=2);auto module=LoadLibraryExW(argv[1],nullptr,DONT_RESOLVE_DLL_REFERENCES);assert(module);
    assert(gameaddr::Verified());steam=gameaddr::Detect()==gameaddr::Steam;moduleBase=reinterpret_cast<uintptr_t>(module);matchedComponent=component.at();
    if(argc==3 && std::wcscmp(argv[2],L"bad")==0) {
        DWORD old=0;auto* at=reinterpret_cast<uint8_t*>(moduleBase+Rva(0x6a514,0x6adc4));assert(VirtualProtect(at,1,PAGE_EXECUTE_READWRITE,&old));*at^=1;
        assert(!vehicle_durability::Install(module,Patch) && !vehicle_durability::Ready() && !patchCalls);
        std::puts("PASS: modified native damage arithmetic rejected before patching");return 0;
    }
    if(argc==3 && std::wcscmp(argv[2],L"failure")==0) {
        failPatch=true;assert(!vehicle_durability::Install(module,Patch) && !vehicle_durability::Ready() && patchCalls==1);
        float damage=90;vehicle_durability::ScaleResponse(component.at(),&damage);assert(damage==90 && checks==0);
        assert(!vehicle_durability::Install(module,Patch) && patchCalls==1);
        std::puts("PASS: failed install stays native-only");return 0;
    }
    protectedVehicle=argc==3 && !std::wcscmp(argv[2],L"protected");
    if(protectedVehicle) {
        // The mod's pre-existing hook owns these seven bytes and can return
        // without charging engine health. Exercise the same caller-visible path.
        uint8_t* health=reinterpret_cast<uint8_t*>(moduleBase+Rva(0x669a0,0x67170));
        const uint8_t skip[]={0xc2,0x04,0x00,0x90,0x90,0x90,0x90};
        DWORD old=0,unused=0;
        assert(VirtualProtect(health,sizeof skip,PAGE_EXECUTE_READWRITE,&old));
        std::memcpy(health,skip,sizeof skip);
        assert(FlushInstructionCache(GetCurrentProcess(),health,sizeof skip));
        assert(VirtualProtect(health,sizeof skip,old,&unused));
    }
    assert(vehicle_durability::Install(module,Patch) && vehicle_durability::Ready() && patchCalls==1);
    assert(vehicle_durability::Install(module,Patch) && patchCalls==1);
    for(unsigned i=0;i<8;++i)for(unsigned j=0;j<4;++j)xmm[i][j]=0x3f000001+i*0x100+j;
    const Harness run=MakeHarness();
    const unsigned beforeOff=checks;Run(run,60,true);assert(checks==beforeOff);
    vehicle_durability::SetEnabled(true);
    for(bool boost:{false,true})for(int stim:{0,1,2,3,4,5,6,7})for(int partType:{1,2,4}) {
        Run(run,60,boost,stim,partType);Run(run,600,boost,stim,partType,1.f);
    }
    for(float damage:{0.f,-0.f,-20.f,std::numeric_limits<float>::infinity(),-std::numeric_limits<float>::infinity(),std::numeric_limits<float>::quiet_NaN()})Run(run,damage,true);
    vehicle_durability::SetEnabled(false);Run(run,90,true);vehicle_durability::SetEnabled(true);
    float amount=30;vehicle_durability::ScaleResponse(component.at()+4,&amount);assert(amount==30);
    // +50% durability: 60 raw damage consumes40 health, exactlyone scaling even
    // though the same native path applies both part and overall health loss.
    Run(run,60,true,1,1,1);assert(component.get<float>(0x8c)==(protectedVehicle?200:160) && part.get<float>(0x6c)==80);
    for(int type=0;type<8;++type)for(int i=0;i<20;++i)Run(run,30,true,type);
    for(int i=0;i<20;++i)Run(run,30,false);
    std::puts("PASS: native part/engine damage, upgrades, register/flag/FX preservation, default Off and live choice");
    return 0;
}
