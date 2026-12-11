// Actual native automatic-update, empty-weapon query and manual CanReload
// fixture. Heavy entity lookup/reserve/event dispatch are bounded test seams.
// Dunia is mapped without initialization; no game or save is opened.
#include "crossbow_reload.h"
#include "arms.h"
#include "gameaddr.h"
#include <array>
#include <cassert>
#include <cstdarg>
#include <cstdio>
#include <cstring>

void LogWrite(const char* f,...){va_list a;va_start(a,f);std::vprintf(f,a);va_end(a);std::puts("");}
volatile bool g_diagLog=false;
namespace {int reportedBuild=gameaddr::Unknown;}
namespace gameaddr {bool Verified(){return reportedBuild!=Unknown;}int Detect(){return reportedBuild;}}
namespace {void* currentWeapon=nullptr;void* localPawn=nullptr;bool inputReady=true;}
namespace arms {bool CrossbowReloadInputReady(void* weapon){return inputReady && weapon==currentWeapon;}void* CurrentWeapon(){return currentWeapon;}void* LocalPawnIdentity(){return localPawn;}}
namespace {
uintptr_t base=0;unsigned patches=0,automaticEvents=0,updates=0;bool failPatch=false,nullOriginal=false,haveReserve=true;
template<size_t N> struct alignas(16) Bytes {
    std::array<uint8_t,N> bytes{};void* ptr(){return bytes.data();}
    uintptr_t address(){return reinterpret_cast<uintptr_t>(ptr());}
    template<class T> void put(size_t at,T value){assert(at+sizeof value<=N);std::memcpy(bytes.data()+at,&value,sizeof value);}
};
Bytes<0x30> pawn,weapon,playerEntity,weaponEntity;
Bytes<16> playerHandle,weaponHandle;
Bytes<0x70> controller;Bytes<0x180> properties;Bytes<0x20> strategy;
using Query=bool(__fastcall*)(void*,void*);
using Update=void(__fastcall*)(void*,void*,float);
void Change(uintptr_t at,const void* source,size_t n) {
    DWORD old=0;assert(VirtualProtect(reinterpret_cast<void*>(at),n,PAGE_EXECUTE_READWRITE,&old));
    std::memcpy(reinterpret_cast<void*>(at),source,n);FlushInstructionCache(GetCurrentProcess(),reinterpret_cast<void*>(at),n);
    DWORD unused=0;assert(VirtualProtect(reinterpret_cast<void*>(at),n,old,&unused));
}
void Jump(uintptr_t at,void* hook,size_t n=5) {
    uint8_t code[16];assert(n<=sizeof code);std::memset(code,0x90,n);code[0]=0xe9;
    const int32_t displacement=int32_t(reinterpret_cast<uintptr_t>(hook)-(at+5));std::memcpy(code+1,&displacement,4);Change(at,code,n);
}
bool Patch(uintptr_t at,const uint8_t* bytes,size_t n,void* hook,void** original) {
    ++patches;assert(!std::memcmp(reinterpret_cast<void*>(at),bytes,n));if(nullOriginal)return true;if(failPatch)return false;
    auto* trampoline=static_cast<uint8_t*>(VirtualAlloc(nullptr,64,MEM_COMMIT|MEM_RESERVE,PAGE_EXECUTE_READWRITE));assert(trampoline);
    std::memcpy(trampoline,bytes,n);trampoline[n]=0xe9;
    const int32_t displacement=int32_t(at+n-(reinterpret_cast<uintptr_t>(trampoline)+n+5));std::memcpy(trampoline+n+1,&displacement,4);
    FlushInstructionCache(GetCurrentProcess(),trampoline,n+5);*original=trampoline;Jump(at,hook,n);return true;
}
void* __fastcall GetPawn(void* w,void*){assert(w==weapon.ptr());return pawn.ptr();}
bool __fastcall Reserve(void*,void*,const void*){return haveReserve;}
bool __fastcall StrategyCanReload(void*,void*){return true;}
void __fastcall StrategyUpdate(void*,void*,float dt){assert(dt==.016f);++updates;}
void __fastcall EndUpdate(void*,void*){}
void Name(const char* value="crossbow") {
    std::memset(properties.bytes.data()+8,0,28);const auto n=std::strlen(value);assert(n<16);
    std::memcpy(properties.bytes.data()+12,value,n+1);properties.put(0x1c,uint32_t(n));properties.put(0x20,15u);
}
void Init() {
    pawn={};weapon={};playerEntity={};weaponEntity={};playerHandle={};weaponHandle={};controller={};properties={};strategy={};
    constexpr uint64_t playerId=0x123400005678ull,weaponId=0x987600005432ull;
    playerHandle.put(0,playerId);playerHandle.put(8,1u);playerHandle.put(12,playerEntity.address());
    weaponHandle.put(0,weaponId);weaponHandle.put(8,1u);weaponHandle.put(12,weaponEntity.address());
    playerEntity.put(8,playerId);playerEntity.put(0x2c,playerHandle.address());
    weaponEntity.put(8,weaponId);weaponEntity.put(0x2c,weaponHandle.address());
    pawn.put(8,playerHandle.address());weapon.put(8,weaponHandle.address());weapon.put(0x18,playerHandle.address());weapon.put(0x24,controller.address());
    controller.put(0,weapon.address());controller.put(4,properties.address());controller.put(0x54,strategy.address());
    controller.put(0x58,uint8_t(1));controller.put(0x5c,uint8_t(1));
    properties.put(0x8c,1);properties.put(0x94,1);properties.put(0xa4,uint8_t(1));Name();
    static uintptr_t table[20]{};table[0x10/4]=reinterpret_cast<uintptr_t>(&StrategyUpdate);table[0x4c/4]=reinterpret_cast<uintptr_t>(&StrategyCanReload);
    strategy.put(0,reinterpret_cast<uintptr_t>(table));currentWeapon=weapon.ptr();localPawn=pawn.ptr();haveReserve=true;
}
void DispatchCounterSeam(uintptr_t nativeUpdate) {
    // Native update has already checked AutoReload, empty/reserve and manual
    // CanReload. Count its dispatch attempt, preserving the remaining update.
    const uintptr_t at=nativeUpdate+0x4b;uint8_t code[11]{0xff,0x05};
    const auto counter=reinterpret_cast<uintptr_t>(&automaticEvents);std::memcpy(code+2,&counter,4);code[6]=0xe9;
    const int32_t displacement=int32_t((nativeUpdate+0xe8)-(at+11));std::memcpy(code+7,&displacement,4);Change(at,code,sizeof code);
}
}
int wmain(int argc,wchar_t** argv) {
    assert(argc>=2);nullOriginal=argc>2 && !std::wcscmp(argv[2],L"--null-original");
    failPatch=nullOriginal || (argc>2 && !std::wcscmp(argv[2],L"--failure"));
    void* reserve=nullptr;
    if(argc>2 && !std::wcscmp(argv[2],L"--relocated"))reserve=VirtualAlloc(reinterpret_cast<void*>(0x10000000),0x19e8000,MEM_RESERVE,PAGE_NOACCESS);
    auto module=LoadLibraryExW(argv[1],nullptr,DONT_RESOLVE_DLL_REFERENCES);assert(module);base=reinterpret_cast<uintptr_t>(module);
    if(reserve)assert(base!=0x10000000);
    const auto dos=reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto nt=reinterpret_cast<const IMAGE_NT_HEADERS32*>(base+dos->e_lfanew);
    const bool steam=nt->FileHeader.TimeDateStamp==0x4aae9636;
    assert(steam || nt->FileHeader.TimeDateStamp==0x49fb4bf6);
    reportedBuild=steam?gameaddr::Steam:gameaddr::GOG;
    if(argc>2 && !std::wcscmp(argv[2],L"--unsupported")) {
        reportedBuild=gameaddr::Unknown;
        assert(!crossbow_reload::Install(module,&Patch) && patches==0 && !crossbow_reload::Ready());
        std::puts("Unsupported game image uses native reload");return 0;
    }
    const uintptr_t automatic=base+(steam?0x131bc0:0x130f90);
    const uintptr_t gate=automatic+0x23;
    const uint8_t saved=*reinterpret_cast<uint8_t*>(gate),changed=saved^1;
    Change(gate,&changed,1);assert(!crossbow_reload::Install(module,&Patch) && !patches);Change(gate,&saved,1);
    assert(crossbow_reload::Install(module,&Patch)==!failPatch && patches==1);
    assert(crossbow_reload::Install(module,&Patch)==!failPatch && patches==1);
    Jump(base+(steam?0x156ba0:0x156190),reinterpret_cast<void*>(&GetPawn));Jump(base+(steam?0x18dc50:0x18bb00),reinterpret_cast<void*>(&Reserve));
    Jump(base+(steam?0x12fa80:0x12eeb0),reinterpret_cast<void*>(&EndUpdate));DispatchCounterSeam(automatic);Init();
    const auto update=reinterpret_cast<Update>(automatic);
    const auto empty=reinterpret_cast<Query>(base+(steam?0x130940:0x12fd70));
    const auto weaponEmpty=reinterpret_cast<Query>(base+(steam?0x130a00:0x12fe30)),canReload=reinterpret_cast<Query>(base+(steam?0x12fdf0:0x12f220));
    assert(!crossbow_reload::Enabled() && !crossbow_reload::Active());
    crossbow_reload::SetEnabled(true);
    assert(!crossbow_reload::Active() && !crossbow_reload::ManualOnly(weapon.ptr()));
    crossbow_reload::SetModelReady(true);
    unsigned cases=0;
    for(unsigned variant=0;variant<23;++variant)for(int clip:{0,1})for(bool ammo:{false,true})for(int jam:{0,1}) {
        Init();inputReady=true;crossbow_reload::SetEnabled(true);crossbow_reload::SetModelReady(true);bool identified=true;
        switch(variant) {
        case 0:break;
        case 1:Name("Dart_Rifle");identified=false;break;
        case 2:Name("crossbow_extra");identified=false;break;
        case 3:currentWeapon=nullptr;identified=false;break;
        case 4:localPawn=nullptr;identified=false;break;
        case 5:weapon.put(0x18,weaponHandle.address());identified=false;break;
        case 6:controller.put(0,uintptr_t(0));identified=false;break;
        case 7:playerHandle.put(0,uint64_t(0));identified=false;break;
        case 8:playerHandle.put(8,0u);identified=false;break;
        case 9:weaponEntity.put(0x2c,uintptr_t(0));identified=false;break;
        case 10:properties.put(0x1c,7u);identified=false;break;
        case 11:properties.put(0x20,7u);identified=false;break;
        case 12:properties.put(0x20,0x100001u);identified=false;break;
        case 13:properties.bytes[20]='x';identified=false;break; // missing terminator
        case 14:{static const char external[]="crossbow";properties.put(12,reinterpret_cast<uintptr_t>(external));properties.put(0x20,31u);break;}
        case 15:properties.put(12,uintptr_t(1));properties.put(0x20,31u);identified=false;break;
        case 16:currentWeapon=weaponEntity.ptr();identified=false;break;
        case 17:playerEntity.put(8,uint64_t(77));identified=false;break;
        case 18:weaponHandle.put(8,0u);identified=false;break;
        case 19:Name("rpg7");identified=false;break;
        case 20:crossbow_reload::SetEnabled(false);identified=false;break;
        case 21:crossbow_reload::SetModelReady(false);identified=false;break;
        case 22:inputReady=false;identified=false;break;
        }
        controller.put(0x20,clip);controller.put(0x18,jam);haveReserve=ammo;
        assert(crossbow_reload::ManualOnly(weapon.ptr())==(identified&&!failPatch));
        // Public native empty-query remains unchanged for trigger/audio/AI
        // callers, including the weapon wrapper's native tail jump.
        const bool nativeEmpty=clip==0 && ammo && !jam;
        assert(empty(controller.ptr(),nullptr)==nativeEmpty);
        assert(weaponEmpty(weapon.ptr(),nullptr)==nativeEmpty);
        assert(canReload(controller.ptr(),nullptr)==nativeEmpty);
        // Invalid controller->weapon variant is safe for the query but cannot
        // enter full native update: that native caller expects a live weapon.
        if(variant==6){++cases;continue;}
        const auto propsBefore=properties.bytes;const auto weaponBefore=weapon.bytes;
        const unsigned before=automaticEvents,previousUpdates=updates;
        update(controller.ptr(),nullptr,.016f);
        assert(automaticEvents-before==unsigned(nativeEmpty && (!identified||failPatch)));
        assert(updates==previousUpdates+1 && properties.bytes==propsBefore && weapon.bytes==weaponBefore);
        ++cases;
    }
    Init();inputReady=true;crossbow_reload::SetEnabled(true);crossbow_reload::SetModelReady(true);const unsigned before=automaticEvents;
    // Repeated held/fresh trigger queries and updates keep an empty crossbow
    // empty without disabling the existing manual reload eligibility.
    for(unsigned i=0;i<240;++i){assert(weaponEmpty(weapon.ptr(),nullptr));assert(canReload(controller.ptr(),nullptr));update(controller.ptr(),nullptr,.016f);}
    assert(automaticEvents-before==(failPatch?240u:0u));
    controller.put(0x20,1);assert(!canReload(controller.ptr(),nullptr));
    // Switching out and back needs no stale latch; a new valid owner is enough.
    currentWeapon=nullptr;assert(!crossbow_reload::ManualOnly(weapon.ptr()));currentWeapon=weapon.ptr();
    assert(crossbow_reload::ManualOnly(weapon.ptr())==!failPatch);
    std::printf("crossbow_reload: %u actual native update/query/manual cases plus240 trigger frames, failure=%d relocated=%d PASS\n",cases,int(failPatch),int(reserve!=nullptr));
}
