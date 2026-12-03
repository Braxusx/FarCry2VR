#include "gameaddr.h"
#include "log.h"
#include <windows.h>
#include <cstring>
#include "common/local_profile.h"

namespace gameaddr {
#include "gogmap.inc"
static volatile LONG g_build = -1;

// Identify the native layout by the engine interfaces we use. Two retail builds
// expose these unrelated vtables at different RVAs. Timestamps, resources, and
// extra sections can legitimately change without moving any of these interfaces.
static bool MatchesLayout(HMODULE module, uint32_t size, fc2vr::native_profile::Build build) {
    using namespace fc2vr::native_profile;
    struct Anchor { uint32_t table, slot, target; };
    constexpr Anchor anchors[] = {
        {0x00d90490, 0, 0x0009d640}, {0x00de9180, 30, 0x0050f650},
        {0x00deb344, 3, 0x00ab39a0}, {0x00df70ec, 1, 0x0060f890}
    };
    const uintptr_t base = reinterpret_cast<uintptr_t>(module);
    for (const auto& row : kLocalMap)
        if (row[build == fc2vr::native_profile::Build::Steam ? 1 : 0] >= size) return false;
    unsigned matches = 0;
    for (const auto& anchor : anchors) {
        const auto table = Rva(build, anchor.table) + 4 * anchor.slot;
        const auto target = Rva(build, anchor.target);
        uint32_t pointer = 0;
        if (size < 4 || table > size - 4 || !target ||
            !ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(base + table), &pointer, 4, nullptr) ||
            pointer != base + target) continue;
        for (const auto& guard : kLocalGuards) {
            if (guard.rva != anchor.target) continue;
            uint8_t actual[128], expected[128];
            if (guard.size <= sizeof(actual) && guard.size <= size - target &&
                Expected(build, uint32_t(base), anchor.target, reinterpret_cast<const uint8_t*>(guard.gog), guard.size, expected) &&
                ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(base + target), actual, guard.size, nullptr) &&
                std::memcmp(actual, expected, guard.size) == 0) ++matches;
            break;
        }
    }
    // A mod can replace one method or vtable slot. Individual hooks still
    // validate the bytes of their own site before installing.
    return matches >= 3;
}
static INIT_ONCE g_detectOnce = INIT_ONCE_STATIC_INIT;
static bool g_localVerified = false;
static BOOL CALLBACK Identify(PINIT_ONCE, void* context, void**) {
    HMODULE module = static_cast<HMODULE>(context);
    const auto* base = reinterpret_cast<const uint8_t*>(module);
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(base + dos->e_lfanew);
    const DWORD ts = nt->FileHeader.TimeDateStamp, size = nt->OptionalHeader.SizeOfImage;
    using Profile = fc2vr::native_profile::Build;
    int build = Unknown;
    if (nt->FileHeader.Machine == IMAGE_FILE_MACHINE_I386 && nt->OptionalHeader.Magic == IMAGE_NT_OPTIONAL_HDR32_MAGIC) {
        if (MatchesLayout(module, size, Profile::Steam)) build = Steam;
        else if (MatchesLayout(module, size, Profile::GOG)) build = GOG;
    }
    g_localVerified = build != Unknown;
    if (!g_localVerified) {
        if (ts == 0x4AAE9636 || size == 0x019E8000) build = Steam;
        else if (ts == 0x49FB4BF6 || size == 0x0192A000) build = GOG;
    }
    InterlockedExchange(&g_build, build);
    LOG("Dunia native layout: %s (timestamp %08x, image size %08x), %s", Name(), unsigned(ts), unsigned(size),
        g_localVerified ? "engine interfaces matched" : "using original byte-checked hooks");
    return TRUE;
}
int Detect() {
    const LONG cached = InterlockedCompareExchange(&g_build, -1, -1);
    if (cached >= 0) return cached;
    HMODULE module = GetModuleHandleW(L"Dunia.dll");
    if (!module) return Unknown;
    InitOnceExecuteOnce(&g_detectOnce, Identify, module, nullptr);
    return g_build;
}
const char* Name() { return g_build == Steam ? "Steam" : g_build == GOG ? "GOG" : "unknown"; }

uint32_t Xlate(uint32_t va) {
    int b = g_build >= 0 ? (int)g_build : Detect();
    if (b != GOG) return va;
    int lo = 0, hi = (int)(sizeof kGogMap / sizeof kGogMap[0]) - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (kGogMap[mid][0] == va) return kGogMap[mid][1];
        if (kGogMap[mid][0] < va) lo = mid + 1; else hi = mid - 1;
    }
    static uint32_t logged[32]; static int nl = 0;
    bool seen = false; for (int i = 0; i < nl; ++i) seen |= logged[i] == va;
    if (!seen && nl < 32) { logged[nl++] = va; LOG("GOG: no address for Steam %08x", (unsigned)va); }
    return 0;
}

bool Verified() {
    return Detect() != Unknown && g_localVerified;
}
static fc2vr::native_profile::Build LocalBuild() {
    using B=fc2vr::native_profile::Build;
    return !Verified() ? B::Unknown : Detect()==Steam ? B::Steam : B::GOG;
}
uint32_t LocalRva(uint32_t gog) { return fc2vr::native_profile::Rva(LocalBuild(),gog); }
uintptr_t LocalAddress(uintptr_t base,uint32_t va) {
    if(va<0x10000000u || !base) return 0;
    const uint32_t rva=LocalRva(va-0x10000000u);
    return rva && base<=UINTPTR_MAX-rva ? base+rva : 0;
}
bool LocalExpected(uintptr_t base,uint32_t rva,const uint8_t* original,unsigned size,uint8_t* out) {
    return fc2vr::native_profile::Expected(LocalBuild(),uint32_t(base),rva,original,size,out);
}
bool LocalMatch(uintptr_t base,uint32_t rva,const uint8_t* original,unsigned size) {
    uint8_t expected[128],actual[128];SIZE_T read=0;
    const uintptr_t address=LocalAddress(base,0x10000000u+rva);
    return size<=sizeof(expected) && address && LocalExpected(base,rva,original,size,expected)
        && ReadProcessMemory(GetCurrentProcess(),(const void*)address,actual,size,&read)
        && read==size && std::memcmp(actual,expected,size)==0;
}
}
