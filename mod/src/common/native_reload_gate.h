#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>

namespace fc2vr::reload {
struct JamAnimationGate {std::array<uint8_t,96> bytes{};size_t size=0;};
// Steam 101317AF / GOG 10130BDF: ESI owns the weapon controller, EBP the
// native animation recipient. Skip only its jam-end animation request for
// manual reloads. Native condition/counter/presentation updates precede this
// seam; both cleared gameplay events follow it. No ammo fields are rewritten.
// The cdecl predicate may clobber volatile registers and floating-point state.
inline JamAnimationGate MakeJamAnimationGate(uint32_t address,uint32_t callback,
    uint32_t nativeContinuation,uint32_t manualContinuation) {
    JamAnimationGate out;
    auto emit=[&](std::initializer_list<uint8_t> bytes){for(auto b:bytes)out.bytes[out.size++]=b;};
    auto rel=[&](uint8_t opcode,uint32_t target){
        emit({opcode});const uint32_t delta=target-(address+uint32_t(out.size)+4);
        for(unsigned i=0;i<4;++i)out.bytes[out.size++]=uint8_t(delta>>(i*8));
    };
    emit({0x9c,0x60,0x89,0xe3}); // pushfd; pushad; mov ebx,esp
    emit({0x81,0xec,0x10,0x02,0,0,0x83,0xe4,0xf0}); // reserve528, align16
    emit({0x0f,0xae,0x04,0x24,0x83,0xec,0x0c,0x56}); // fxsave; pad12; push esi (cdecl call aligned16)
    rel(0xe8,callback);
    emit({0x83,0xc4,0x10,0x85,0xc0,0x0f,0xae,0x0c,0x24}); // discard argument/padding; test; fxrstor
    emit({0x74,0x09}); // native: skip manual restore/jump
    emit({0x89,0xdc,0x61,0x9d});rel(0xe9,manualContinuation);
    emit({0x89,0xdc,0x61,0x9d}); // mov esp,ebx; popad; popfd
    emit({0x8b,0x06,0x8b,0x48,0x24}); // original mov eax,[esi]; mov ecx,[eax+24]
    rel(0xe9,nativeContinuation);
    return out;
}
}
