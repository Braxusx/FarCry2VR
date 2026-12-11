// Full production matcher -> production detour -> actual retail part/health
// arithmetic. Reuse the native-layout identity fixtures, with no matcher stub.
#define wmain VehicleIdentityCasesMain
#include "vehicle_player.cpp"
#undef wmain
#include "vehicle_durability.h"
#include <vector>
#include <cmath>
namespace {
uintptr_t responseRva, healthRva;
struct Code {
    std::vector<uint8_t> bytes;
    void b(uint8_t v){bytes.push_back(v);}
    void d(uintptr_t v){uint32_t n=uint32_t(v);auto* p=reinterpret_cast<uint8_t*>(&n);bytes.insert(bytes.end(),p,p+4);}
    void seq(std::initializer_list<uint8_t> v){bytes.insert(bytes.end(),v.begin(),v.end());}
    void* executable(){auto* p=VirtualAlloc(nullptr,bytes.size(),MEM_COMMIT|MEM_RESERVE,PAGE_READWRITE);assert(p);std::memcpy(p,bytes.data(),bytes.size());DWORD old=0;assert(VirtualProtect(p,bytes.size(),PAGE_EXECUTE_READ,&old));FlushInstructionCache(GetCurrentProcess(),p,bytes.size());return p;}
};
alignas(16) Bytes<0x84> part{};
alignas(16) Bytes<0x60> stimulus{};
float inputDamage=60,seenDamage=0;
void* installed=nullptr;
void* Continuation(){
    Code c;auto* start=reinterpret_cast<uint8_t*>(base+responseRva);
    c.bytes.insert(c.bytes.end(),start,start+0x6a55b-0x6a50c);
    c.seq({0x8b,0x44,0x24,0x60,0xa3});c.d(reinterpret_cast<uintptr_t>(&seenDamage));
    c.seq({0x81,0xc4});c.d(0x90);c.seq({0x61,0x9d,0xc3});
    auto* p=static_cast<uint8_t*>(VirtualAlloc(nullptr,c.bytes.size(),MEM_COMMIT|MEM_RESERVE,PAGE_READWRITE));assert(p);
    std::memcpy(p,c.bytes.data(),c.bytes.size());const size_t rel=0x6a556-0x6a50c+1;
    const int32_t delta=int32_t((base+healthRva)-(reinterpret_cast<uintptr_t>(p)+rel+4));std::memcpy(p+rel,&delta,4);
    DWORD old=0;assert(VirtualProtect(p,c.bytes.size(),PAGE_EXECUTE_READ,&old));FlushInstructionCache(GetCurrentProcess(),p,c.bytes.size());return p;
}
bool PatchDamage(uintptr_t at,const uint8_t* expected,size_t size,void* hook,void** original){
    assert(at==base+responseRva && size==6 && !std::memcmp(reinterpret_cast<void*>(at),expected,size));
    installed=hook;*original=Continuation();return true;
}
using Harness=void(__cdecl*)();
Harness MakeDamageHarness(){
    Code c;c.seq({0x9c,0x60,0x81,0xec});c.d(0x90);
    c.seq({0xa1});c.d(reinterpret_cast<uintptr_t>(&inputDamage));c.seq({0x89,0x44,0x24,0x60});
    c.seq({0xc6,0x44,0x24,0x17,0x01});
    c.b(0xbb);c.d(Ptr(physics));c.b(0xbe);c.d(Ptr(stimulus));c.b(0xbf);c.d(Ptr(part));
    c.b(0xba);c.d(7);c.seq({0x39,0x56,0x48}); // original type7 branch flags.
    c.seq({0xff,0x25});c.d(reinterpret_cast<uintptr_t>(&installed));return reinterpret_cast<Harness>(c.executable());
}
template<size_t N> float Float(const Bytes<N>& b,size_t at){float v=0;std::memcpy(&v,b.data()+at,4);return v;}
unsigned cases=0;
void Damage(Harness run,bool reduced,float upgrade=1.f,int type=1){
    Put(physics,0x88,200.f);Put(physics,0x8c,200.f);Put(physics,0x94,upgrade);
    physics[0x102]=physics[0x106]=1;
    part={};stimulus={};Put(part,0x6c,120.f);Put(part,0x7c,1);Put(stimulus,0x48,type);seenDamage=-1;
    run();const float expected=reduced?40.f:60.f;
    assert(seenDamage==expected);
    assert(std::fabs(Float(physics,0x8c)-(200.f-expected*upgrade))<.0001f);
    assert(std::fabs(Float(part,0x6c)-(type==7?120.f:120.f-expected*upgrade))<.0001f);++cases;
}
void Reason(vehicle_player::MatchReason expected,uint64_t vehicleId=CarId){
    vehicle_player::MatchDiagnostic d{};
    assert(vehicle_player::MatchesVehiclePhysics(Ptr(physics),&d)==(expected==vehicle_player::MatchReason::Matched));
    assert(d.reason==expected && d.componentVehicleId==vehicleId);
    assert(std::strcmp(vehicle_player::MatchReasonName(expected),"unknown"));
}
}
int wmain(int argc,wchar_t** argv){
    assert(argc>=2);auto module=LoadLibraryExW(argv[1],nullptr,DONT_RESOLVE_DLL_REFERENCES);assert(module);base=reinterpret_cast<uintptr_t>(module);
    SelectLayout(module);
    const bool steam=gameaddr::Detect()==gameaddr::Steam;
    responseRva=steam?0x6adbc:0x6a50c;
    healthRva=steam?0x67170:0x669a0;
    assert(vehicle_player::Initialize(module) && vehicle_durability::Install(module,PatchDamage));
    vehicle_player::SetTracking(true);
    vehicle_durability::SetEnabled(true);
    auto* slot=reinterpret_cast<uintptr_t*>(base+worldSlot);const auto old=*slot;*slot=Ptr(world);Init();
    const Harness run=MakeDamageHarness();
    Reason(vehicle_player::MatchReason::NoLease);Damage(run,false);
    Good();Reason(vehicle_player::MatchReason::Matched);Damage(run,true);Damage(run,true,.75f);Damage(run,true,1.f,7);
    // Valid AI owner and invalid component cannot inherit the player's bonus.
    Put(physics,8,Ptr(otherOwner.handle));Reason(vehicle_player::MatchReason::DifferentOwner,CarId+1);Damage(run,false);
    Put(physics,8,uintptr_t(1));Reason(vehicle_player::MatchReason::InvalidComponent,0);Damage(run,false);
    Init();Good();Put(wrappers,0,Ptr(wrapper)+4);Reason(vehicle_player::MatchReason::Wrapper);Damage(run,false);
    Init();Good();Put(seats,0x78,CarId+1);Reason(vehicle_player::MatchReason::DriverSeat);Damage(run,false);
    Init();Good();Put(impl,0,base+1);Reason(vehicle_player::MatchReason::OwnerGraph);Damage(run,false);
    Init();Good();Sleep(270);Reason(vehicle_player::MatchReason::StaleLease);Damage(run,false);
    Good();vehicle_durability::SetEnabled(false);Damage(run,false);vehicle_durability::SetEnabled(true);Damage(run,true);
    vehicle_player::Clear();Reason(vehicle_player::MatchReason::NoLease);Damage(run,false);
    *slot=old;std::printf("PASS: %u integrated real matcher/detour/native health cases; diagnostic reasons verified\n",cases);return 0;
}
