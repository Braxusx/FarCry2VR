#include "vehicle_durability.h"
#include "vehicle_player.h"
#include "log.h"
#include "vehicle_physics_image.h"
#include <atomic>
#include <cmath>
#include <cstring>

namespace vehicle_durability {
namespace {
vehicle_physics::Image image;
uintptr_t damageRva=0;
constexpr uint8_t DamageLoad[]={0xf3,0x0f,0x10,0x44,0x24,0x60};
void* original=nullptr;
void* stub=nullptr;
bool attempted=false;
std::atomic<bool> ready{false};
alignas(4) LONG enabled=0;
SRWLOCK installLock=SRWLOCK_INIT;
bool Verify() {
    // CVehiclePart::ApplyStim's response has already been calculated into a
    // private stack object. EBX is the CVehiclePhysComponent argument. The
    // original CMP immediately before our MOVSS supplies ZF to the fire-type
    // branch immediately afterward, so the detour must preserve flags too.
    const uint8_t response[]={0x8b,0x16,0x8b,0x52,0x2c,0x8d,0x44,0x24,0x60,0x50,0x8d,0x4c,0x24,0x30,
        0x51,0x8b,0xce,0xff,0xd2,0x8a,0x44,0x24,0x7c,0xa8,0x01,0xba,0x07,0,0,0,0x74,0x52,
        0x39,0x56,0x48,0xf3,0x0f,0x10,0x44,0x24,0x60,0x74,0x1a};
    const uint8_t part[]={0xf3,0x0f,0x10,0x8b,0x94,0,0,0,0xf3,0x0f,0x10,0x57,0x6c,
        0xf3,0x0f,0x59,0xc8,0xf3,0x0f,0x5c,0xd1,0xf3,0x0f,0x11,0x57,0x6c};
    const uint8_t health[]={0xf3,0x0f,0x10,0x8b,0x94,0,0,0,0x51,0xf3,0x0f,0x59,0xc8,0x8b,0xcb,
        0xf3,0x0f,0x11,0x0c,0x24};
    const uint8_t componentArgument[]={0x8b,0x5d,0x0c};
    const uint8_t caller[]={0x8b,0x55,0x08,0x50,0x51,0x53,0x52,0x8b,0xce};
    const uint8_t healthBody[]={0x0f,0x57,0xc9,0x74,0x2c,
        0x80,0xb9,0x06,0x01,0,0,0,0x74,0x23,0xf3,0x0f,0x10,0x81,0x8c,0,0,0,
        0xf3,0x0f,0x5c,0x44,0x24,0x04};
    const auto nativeHealth=image.Rva(0x669a0,0x67170);
    const auto callerRva=image.Rva(0x70c5e,0x7157e);
    // The existing indestructible-vehicle option hooks the first seven bytes of
    // ApplyHealthDamage. Verify its call target and untouched calculation.
    return image.Match(damageRva-0x23,response) && image.Match(damageRva,DamageLoad) &&
        image.Match(damageRva+8,part) && image.Match(damageRva+0x36,health) &&
        image.Calls(damageRva+0x4a,nativeHealth) && image.Match(damageRva-0x1cb,componentArgument) &&
        image.Match(callerRva,caller) && image.Calls(callerRva+9,image.Rva(0x6a2a0,0x6ab50)) &&
        image.Match(nativeHealth+7,healthBody);
}

void __cdecl ScaleResponse(uintptr_t component,float* damage) {
    // This is the native response on the caller's stack. Repairs and invalid
    // amounts pass through without touching any shared game object.
    if(ready.load(std::memory_order_acquire) && InterlockedCompareExchange(&enabled,0,0) &&
        damage && std::isfinite(*damage) && *damage>0.f && vehicle_player::MatchesVehiclePhysics(component))
        *damage*=2.f/3.f;
}

void* MakeStub() {
    auto* memory=static_cast<uint8_t*>(VirtualAlloc(nullptr,128,MEM_COMMIT|MEM_RESERVE,PAGE_READWRITE));
    if(!memory)return nullptr;
    uint8_t* q=memory;
    const auto byte=[&](uint8_t v){*q++=v;};
    const auto word=[&](uintptr_t v){const uint32_t value=static_cast<uint32_t>(v);std::memcpy(q,&value,4);q+=4;};
    byte(0x9c);                                    // pushfd: the following native branch uses ZF
    byte(0x83);byte(0x3d);word(reinterpret_cast<uintptr_t>(&enabled));byte(0);
    byte(0x75);byte(7);                            // enabled -> full callback
    byte(0x9d);byte(0xff);byte(0x25);word(reinterpret_cast<uintptr_t>(&original));
    byte(0x60);                                    // pushad
    byte(0x89);byte(0xe5);                         // mov ebp,esp (saved frame)
    byte(0x81);byte(0xec);word(528);               // sub esp,528
    byte(0x83);byte(0xe4);byte(0xf0);              // and esp,-16
    byte(0x0f);byte(0xae);byte(0x04);byte(0x24);   // fxsave [esp]
    byte(0x89);byte(0xe7);                         // mov edi,esp (FX area)
    byte(0x83);byte(0xec);byte(0x08);              // 16-byte alignment at call
    byte(0x8d);byte(0x85);word(0x84);              // original esp+60 = saved ebp+84
    byte(0x50);                                  // push damage address
    byte(0xff);byte(0x75);byte(0x10);              // push saved ebx/component
    byte(0xe8);word(reinterpret_cast<uintptr_t>(&ScaleResponse)-(reinterpret_cast<uintptr_t>(q)+4));
    byte(0x83);byte(0xc4);byte(0x10);              // discard arguments/alignment
    byte(0x0f);byte(0xae);byte(0x0f);              // fxrstor [edi]
    byte(0x89);byte(0xec);                         // mov esp,ebp
    byte(0x61);byte(0x9d);                         // popad; popfd
    byte(0xff);byte(0x25);word(reinterpret_cast<uintptr_t>(&original)); // original MOVSS then native continuation
    DWORD old=0;
    if(!VirtualProtect(memory,128,PAGE_EXECUTE_READ,&old)) {VirtualFree(memory,0,MEM_RELEASE);return nullptr;}
    FlushInstructionCache(GetCurrentProcess(),memory,size_t(q-memory));
    return memory;
}
}

bool Install(HMODULE module,PatchFn patch) {
    static_assert(sizeof(void*)==4,"The native adapter is x86 only");
    AcquireSRWLockExclusive(&installLock);
    if(attempted) {
        const bool result=image.base==reinterpret_cast<uintptr_t>(module) && ready.load(std::memory_order_acquire);
        ReleaseSRWLockExclusive(&installLock);return result;
    }
    attempted=true;
    const bool identified=image.Identify(module);
    damageRva=image.Rva(0x6a50c,0x6adbc);
    bool ok=identified && patch && Verify();
    if(ok)stub=MakeStub();
    ok=ok && stub && patch(image.base+damageRva,DamageLoad,sizeof DamageLoad,stub,&original) && original;
    if(!ok && stub && !original) { VirtualFree(stub,0,MEM_RELEASE);stub=nullptr; }
    ready.store(ok,std::memory_order_release);
    LOG("vehicle durability: ready=%d incoming damage=2/3 player driver only",ok?1:0);
    ReleaseSRWLockExclusive(&installLock);return ok;
}
bool Ready(){return ready.load(std::memory_order_acquire);}
void SetEnabled(bool value){InterlockedExchange(&enabled,value ? 1 : 0);}
}
