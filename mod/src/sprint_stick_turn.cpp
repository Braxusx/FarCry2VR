#include "sprint_stick_turn.h"
#include "gameaddr.h"
#include "native_call.h"
#include <cmath>
#include <cstring>

namespace sprint_stick_turn {
namespace {
using FrameTime = float (__thiscall*)(void*);
FrameTime originalFrameTime=nullptr;
Owned owns=nullptr;

template<class T> T Read(const void* base,size_t offset) {
    T value;
    std::memcpy(&value,static_cast<const unsigned char*>(base)+offset,sizeof value);
    return value;
}

// Only the horizontal look integration calls this adapter. The native player
// controller retains its original attenuated input for sprint transitions.
extern "C" __declspec(noinline) float __cdecl Fc2VrSprintYawTime(void* timer,const void* controller) {
    const float dt=originalFrameTime(timer);
    if (!(dt>0) || !std::isfinite(dt) || Read<uint8_t>(controller,0x18)) return dt;
    const float horizontal=Read<float>(controller,0x14);
    const auto pawn=Read<const void*>(controller,0x20);
    if (horizontal==0 || !std::isfinite(horizontal) || !pawn || !owns(pawn,horizontal)) return dt;
    const auto data=Read<const void*>(pawn,0x10);
    if (!data || !(Read<uint8_t>(data,0x2d4)&0x40)) return dt;
    // CPawnBody begins at pawn data +4. Its sprint turn modifier is at +0xa4.
    const float modifier=Read<float>(data,0xa8);
    if (!(modifier>0 && modifier<1)) return dt;
    const float corrected=dt/modifier;
    return std::isfinite(corrected) ? corrected : dt;
}

// The retail call passes the clock in ECX. Both builds keep the specific
// movement controller in EDI at this call. Return the scalar in x87 ST(0).
__declspec(naked) void YawClockBridge() {
#if defined(_MSC_VER)
    __asm {
        push edi
        push ecx
        call Fc2VrSprintYawTime
        add esp, 8
        ret
    }
#else
    __asm__ volatile("pushl %edi\n\tpushl %ecx\n\tcalll _Fc2VrSprintYawTime\n\taddl $8,%esp\n\tretl");
#endif
}
}
bool Install(HMODULE engine,Owned ownsTurn) {
    if (!engine || engine!=GetModuleHandleW(L"Dunia.dll") || !ownsTurn || !gameaddr::Verified()) return false;
    if (originalFrameTime) return owns==ownsTurn;
    const bool steam=gameaddr::Detect()==gameaddr::Steam;
    const auto base=reinterpret_cast<uintptr_t>(engine);
    const auto yaw=base+(steam?0x143c5f:0x1431bf);
    const auto clock=base+(steam?0x29b1f0:0x2992c0);
    // The two clock calls are independent. The first integrates pitch, the
    // second yaw. Confirm the surrounding instructions and both callees.
    const uint8_t pitchMultiply[]={0xd8,0x4f,0x10,0x8b,0x0d};
    const uint8_t savePitch[]={0xd9,0x5c,0x24,0x0c};
    const uint8_t yawMultiply[]={0xd8,0x4f,0x14,0x8b,0x4f,0x20,0xd9,0xe0,0xd9,0x5c,0x24,0x08};
    const auto* site=reinterpret_cast<const uint8_t*>(yaw);
    if (site[-18]!=0xe8 || yaw-13+Read<int32_t>(site-17,0)!=clock ||
        std::memcmp(site-13,pitchMultiply,sizeof pitchMultiply) ||
        std::memcmp(site-4,savePitch,sizeof savePitch) ||
        std::memcmp(site+5,yawMultiply,sizeof yawMultiply)) return false;
    owns=ownsTurn;
    return native_call::Redirect(yaw,clock,reinterpret_cast<void*>(&YawClockBridge),
                                 reinterpret_cast<void**>(&originalFrameTime));
}
}
