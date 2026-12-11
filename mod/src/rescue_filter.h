#pragma once
#include <windows.h>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string_view>
#include "gameaddr.h"

namespace rescue_filter {

inline std::atomic<bool> enabled{false};
inline void SetEnabled(bool value) { enabled.store(value, std::memory_order_relaxed); }

// CAnimSequence::Animate passes the current sequence in its animation context.
// All five stock rescue names exceed Dunia's 15-character inline string limit.
struct Sequence {
    std::uint8_t prefix[0x18];
    union { const char* heapName; char inlineName[16]; };
    std::uint32_t length, capacity;
};
struct AnimationContext {
    std::uint8_t prefix[0x0c];
    const Sequence* sequence;
};
static_assert(offsetof(Sequence, length) == 0x28 && offsetof(AnimationContext, sequence) == 0x0c);

inline bool IsBuddyRescue(const AnimationContext* context) {
    const auto* seq = context ? context->sequence : nullptr;
    if (!seq || seq->length < 16 || seq->length > 36 || seq->length > seq->capacity || !seq->heapName)
        return false;
    const std::string_view name(seq->heapName, seq->length);
    return name == "PostFx.Rescue.BlackOut" || name == "PostFx.Rescue.Rescue_Fade_From_Black" ||
           name == "PostFx.Rescue.Rescue_Fade_To_Black" || name == "PostFx.Rescue.Start" ||
           name == "PostFx.Rescue.Stop";
}

// Values at the end of the stock rescue recovery curve, in native sample order.
inline constexpr float blurTint[] = {0,0,1,1, 1,1,1,0};
inline constexpr float distortion[] = {0,0,0,0};
inline constexpr float noise[] = {0,8,0,0};
inline constexpr float colorRemap[] = {0,0,0,0,0};

using NativeSample = float (__thiscall*)(void*, float, float*);
template<unsigned SlotBytes, auto& Neutral>
float __fastcall Sample(void* track, const AnimationContext* context, float time, float* values) {
    const auto table = *static_cast<NativeSample**>(track);
    const float result = table[SlotBytes / sizeof(void*)](track, time, values);
    if (enabled.load(std::memory_order_relaxed) && IsBuddyRescue(context))
        std::memcpy(values, Neutral, sizeof(Neutral));
    return result;
}

using SampleFn = float (__fastcall*)(void*, const AnimationContext*, float, float*);
struct SampleSite {
    std::uint32_t gogRva, steamRva;
    std::uint8_t slot, outputOffset, trackRegister;
    SampleFn sample;
};

// The movie node reads its time from the original context and discards the
// sampler's x87 return. Only the four sampled value buffers are intercepted.
// ParamId 16 has its own sampler and still draws the original transport fade.
inline const SampleSite sites[] = {
    {0x633302, 0x640fe2, 0xa0, 0x40, 0xcb, &Sample<0xa0, blurTint>},
    {0x633b60, 0x641840, 0x9c, 0x20, 0xcf, &Sample<0x9c, distortion>},
    {0x633c37, 0x641917, 0x9c, 0x20, 0xcf, &Sample<0x9c, noise>},
    {0x633dc8, 0x641aa8, 0xa8, 0x40, 0xcf, &Sample<0xa8, colorRemap>},
};

inline bool Install(std::uintptr_t base, gameaddr::Build build) {
    if (!base || (build != gameaddr::GOG && build != gameaddr::Steam)) return false;
    static_assert(sizeof(void*) == 4, "Dunia movie sampler is Win32");
    const auto address = [=](const SampleSite& s) {
        return reinterpret_cast<std::uint8_t*>(base + (build == gameaddr::GOG ? s.gogRva : s.steamRva));
    };
    constexpr size_t window = 19;
    for (const auto& s : sites) {
        const std::uint8_t expected[] = {
            0x8b, static_cast<std::uint8_t>(s.trackRegister == 0xcb ? 0x13 : 0x17), 0xd9,0x44,0x24,0x18,
            0x8b,0x92,s.slot,0,0,0, 0x8d,0x44,0x24,s.outputOffset, 0x50,0x51,0x8b,s.trackRegister,
            0xd9,0x1c,0x24,0xff,0xd2, 0xdd,0xd8
        };
        if (std::memcmp(address(s) - 6, expected, sizeof(expected))) return false;
    }
    // Installed once during startup. Make the whole span writable before
    // changing any site, so an incompatible image gets the stock behavior.
    auto* first = address(sites[0]);
    const size_t span = address(sites[3]) + window - first;
    DWORD protection;
    if (!VirtualProtect(first, span, PAGE_EXECUTE_READWRITE, &protection)) return false;
    for (const auto& s : sites) {
        auto* p = address(s);
        // Pass the current animation context in EDX. Keep the native stack
        // arguments and track in ECX, then call the typed wrapper directly.
        std::uint8_t call[window] = {0x8b,0x55,0x08}; // mov edx,[ebp+8]
        std::memcpy(call + 3, p + 6, 11);            // lea/push/push/mov/fstp
        call[14] = 0xe8;
        const std::uint32_t displacement = reinterpret_cast<std::uintptr_t>(s.sample)
                                         - reinterpret_cast<std::uintptr_t>(p + window);
        std::memcpy(call + 15, &displacement, sizeof(displacement));
        std::memcpy(p, call, window);
    }
    FlushInstructionCache(GetCurrentProcess(), first, span);
    DWORD ignored;
    VirtualProtect(first, span, protection, &ignored);
    return true;
}
} // namespace rescue_filter
