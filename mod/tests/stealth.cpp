// Synthetic pawn, sensory memory and damage callbacks. No running game needed.
#include <windows.h>
#include <cassert>
#include <cstdio>
#include <cstdint>
#include <cmath>
#include "common/prone.h"
#define LOG(...) std::printf(__VA_ARGS__)
using PatchFn=bool(*)(uintptr_t,const uint8_t*,size_t,void*,void**);
namespace controls { bool LoadingControls(){return false;} }
namespace gameaddr { enum {Steam}; bool Verified(){return false;} int Detect(){return Steam;} }
uintptr_t g_base=0;
uintptr_t A(uintptr_t x){return x;}
uint8_t *g_playerEntR,*g_curWeapon;
uint32_t g_typeKey;
std::atomic<uintptr_t> meleeOwner{};
uint8_t* EntOfHandle(uint8_t* h){return h?*reinterpret_cast<uint8_t**>(h+12):nullptr;}
#include "arms_stealth.inl"
template<class T> void Put(uint8_t* p,int offset,T value){memcpy(p+offset,&value,sizeof value);}
uint8_t memoryEntry[80]{},health[32]{};
float __fastcall Eval(void*,void*,uint8_t*,bool*){return .6f;}
bool __fastcall Lookup(void*,void*,const uint32_t* id,uint8_t** result){
    assert(*id==17);*result=memoryEntry;return true;
}
void __fastcall Hit(uint8_t*,void*,const uint8_t*){Put(health,16,0.f);}
int main(){
    using namespace stealth;
    uint8_t pawn[48]{},context[48]{},actor[1024]{},listener[1024]{},proxy[20]{},player[20]{},processor[16]{},stim[128]{},component[128]{};
    pawnTable=42;active=true;sight=Eval;lookup=Lookup;damage=Hit;
    Put(actor,0,42u);Put(listener,0,42u);Put(listener,0x2b0,context);
    Put(actor,0x268,pawn);Put(pawn,16,uintptr_t(123));Put(context,12,actor);
    bool applies=true;
    assert(Sight(nullptr,nullptr,context,&applies)==.6f);
    fc2vr::prone::enabled=true;fc2vr::prone::Observe(123);fc2vr::prone::request=123;
    assert(fabs(Sight(nullptr,nullptr,context,&applies)-.48f)<.0001f);
    Put(pawn,16,uintptr_t(124));assert(Sight(nullptr,nullptr,context,&applies)==.6f);
    Put(actor,4,proxy);Put(actor,12,17u);Put(proxy,0,uint64_t(1234));Observe(actor);
    g_playerEntR=player;Put(player,12,player);Put(stim,0x40,player);
    Put(processor,4,listener);Put(component,8,proxy);Put(component,0x44,health);
    g_curWeapon=player;Put(stim,0x48,1);Put(stim,0x58,2);
    assert(!Filter(processor,stim));
    g_typeKey=0x08c66af9;assert(Filter(processor,stim));
    Put(stim,0x58,8);assert(!Filter(processor,stim));
    Put(stim,0x48,2);assert(!Filter(processor,stim));
    Put(stim,0x48,5);Put(health,16,50.f);g_typeKey=0;meleeOwner=uintptr_t(player);
    Damage(component,nullptr,stim);
    assert(!Filter(processor,stim));
    Put(stim,0x40,uintptr_t(0));Put(stim,0x3c,proxy);Put(stim,0x48,2);
    assert(Filter(processor,stim));
    Put(memoryEntry,0,1u);Put(memoryEntry,0x44,.8f);assert(!Filter(processor,stim));
    Put(memoryEntry,0,0u);Put(listener,0x274,4u);assert(!Filter(processor,stim));
    Put(listener,0x274,1u);fallen[0].tick-=801;assert(!Filter(processor,stim));
    puts(" PASS");
}
