// Win32 regression fixture. Map the supplied retail engine without starting the game.
// Supply controlled controller/stance state to the same adapter used by the mod.
#include <windows.h>
#include <array>
#include <cassert>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include "../../mod/src/gameaddr.h"
#include "../../mod/src/log.h"
#include "../../mod/src/common/weapon_accuracy.h"

void LogWrite(const char* format, ...) {
    va_list args;
    va_start(args, format);
    std::vprintf(format, args);
    va_end(args);
    std::puts("");
}
volatile bool g_diagLog = false;
namespace controls {
bool normal = true, mounted = false;
void* support = nullptr;
bool NormalControls() { return normal; }
bool MountedWeapon() { return mounted; }
bool DrivingSidearm() { return false; }
bool SupportingWeapon(void* w) { return w && support == w; }
}
namespace xr {
bool current[2]{true, true};
bool InputCurrent(unsigned, int hand) { return current[hand]; }
}
void Lock() {}
void Unlock() {}
static void *g_pawn, *g_curWeapon, *g_shotWeapon;
static bool g_shotValid = true;
static unsigned g_shotSource;
using PatchFn = bool (*)(uintptr_t, const uint8_t*, size_t, void*, void**);
#include "../../mod/src/arms_spread.inl"

static SpreadProfileFn adapter;
bool BindNative(uintptr_t at, const uint8_t* bytes, size_t count, void* replacement, void** original) {
    if (std::memcmp(reinterpret_cast<void*>(at), bytes, count)) return false;
    *original = reinterpret_cast<void*>(at);
    adapter = reinterpret_cast<SpreadProfileFn>(replacement);
    return true;
}
int wmain(int argc, wchar_t** argv) {
    if (argc != 3) return 2;
    auto module = LoadLibraryExW(argv[1], nullptr, DONT_RESOLVE_DLL_REFERENCES);
    if (!module) return 3;
    if (!wcscmp(argv[2], L"unknown")) return gameaddr::Verified() ? 4 : 0;
    assert(gameaddr::Verified());
    assert(gameaddr::Detect() == (!wcscmp(argv[2], L"steam") ? gameaddr::Steam : gameaddr::GOG));
    assert(InstallSpreadProfile(reinterpret_cast<uintptr_t>(module), BindNative));
    alignas(16) uint8_t state[0x500]{}, pawn[0x30]{}, npc[0x30]{}, strategy[0x60]{}, tuning[0x500]{};
    int weapon = 0, other = 0;
    *reinterpret_cast<void**>(pawn + 0x10) = state;
    *reinterpret_cast<void**>(npc + 0x10) = state;
    *reinterpret_cast<void**>(strategy + 0x40) = &weapon;
    *reinterpret_cast<void**>(strategy + 0x50) = tuning;
    g_pawn = pawn;
    g_curWeapon = g_shotWeapon = &weapon;
    const auto check = [&](void* owner, int expectedNative, int expectedVR) {
        assert(o_SpreadProfile(strategy, nullptr, owner) == tuning + expectedNative);
        assert(adapter(strategy, nullptr, owner) == tuning + expectedVR);
    };
    check(pawn, 0x234, 0x234);                             // One hand
    controls::support = &weapon;
    check(pawn, 0x234, 0x30c);                             // Supported standing
    check(npc, 0x234, 0x234);
    controls::support = &other;
    check(pawn, 0x234, 0x234);                             // Support belongs to previous weapon
    controls::support = &weapon;
    for (int hand : {0, 1}) {
        xr::current[hand] = false;
        check(pawn, 0x234, 0x234);
        xr::current[hand] = true;
    }
    controls::mounted = true;
    check(pawn, 0x234, 0x234);
    controls::mounted = false;
    controls::normal = false;
    check(pawn, 0x234, 0x234);
    controls::normal = true;
    *reinterpret_cast<uint32_t*>(state + 0x2d0 + 0xa4) = 1; // Crouching
    check(pawn, 0x2a0, 0x378);
    controls::support = nullptr;
    check(pawn, 0x2a0, 0x2a0);
    controls::support = &weapon;
    state[0x2d0 + 4] = 8;
    *reinterpret_cast<float*>(state + 0xd8 + 0x14) = 1.0f; // Native ADS fully raised
    check(pawn, 0x378, 0x378);
    *reinterpret_cast<uint32_t*>(state + 0x2d0 + 0xa4) = 0;
    check(pawn, 0x30c, 0x30c);
    state[0x49b] = 1;                                     // Jump overrides both
    check(pawn, 0x3e4, 0x3e4);
    std::puts("Native spread cases passed");
}
