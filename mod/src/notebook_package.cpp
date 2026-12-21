// Native Magma loading design adapted from jbebe/farcry-sdk, FCSE
// ui/magma_package.cpp and page_assets.cpp, commit
// e3211ba3601854960ab3898005f519adb2fe9337 (Unlicense).
// This module does not import FCSE's loader, plugin system or allocator.
#include "notebook_package.h"
#include "common/notebook_model.h"
#include "notebook_assets_generated.h"
#include "notebook_display.h"
#include "gameaddr.h"
#include "log.h"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <cstring>
#include <initializer_list>
#include <limits>
#include <string_view>

namespace notebook_package {
namespace {
// A missing native page prevents the entire settings menu from binding.
constexpr bool PackageMatchesNotebook() {
    if (std::size(notebook_assets::pageNames) != size_t(notebook::Page::Count)) return false;
    for (size_t i=0; i<std::size(notebook_assets::pageNames); ++i)
        if (std::string_view(notebook_assets::pageNames[i]) != notebook::PageName(static_cast<notebook::Page>(i))) return false;
    return true;
}
static_assert(PackageMatchesNotebook(), "Regenerate the notebook packages for these settings pages.");
static_assert(sizeof(void*) == 4, "Native notebook ABI requires x86");
size_t g_imageSize = 0;

// GOG RVAs, resolved from the pinned SDK table then checked against local
// Dunia.dll SHA256 7b82f20088e5c046a99fcaed65dc8bbb8202fd622a69737be83e00686b172d53.
// Do not run these through gameaddr::Xlate a second time.
constexpr uint32_t kFileNameCtor = 0x005DAF20;
constexpr uint32_t kFileNameSetIdentifier = 0x005DB3C0;
constexpr uint32_t kReaderOpen = 0x0060F890;
constexpr uint32_t kReaderGetFileSize = 0x0060F800;
constexpr uint32_t kDisplayConfig = 0x0031FB50;
constexpr uint32_t kEngineVtable = 0x00DEB344;
constexpr uint32_t kReaderVtable = 0x00DF70EC;
constexpr uint32_t kFileNameVtable = 0x00DEA4AC;
constexpr uint32_t kLoadPackage = 0x00AB39A0;
constexpr char kVirtualIdentifier[] = "UI\\fc2vr.mgb";
constexpr size_t kFileNameSize = 0x24;
static_assert(sizeof(kVirtualIdentifier) <= 16, "Keep native filename inline");

// These guard both callable entries and the object-layout/cleanup assumptions.
// Absolute image operands are adjusted for relocation by Guard(). Neither hook
// prefix contains a relative operand; PatchFn's trampoline does not relocate.
constexpr uint8_t kCtorBytes[] = {0x51,0x56,0x8b,0xf1,0x8d,0x4e,0x04,0xc7,0x06,0xac,0xa4,0xde,0x10,0xe8,0x1e,0x41,0x66,0x00,0x33,0xc0,0x8d,0x4c,0x24,0x07,0x88,0x44,0x24,0x07,0x89,0x46,0x1c,0x8d,0x46,0x0c,0x51,0x50,0xc7,0x46,0x20,0x0f,0x00,0x00,0x00,0xff,0x15,0x80,0xa3,0xd7,0x10,0x83,0xc4,0x08,0x8b,0xc6,0x5e,0x59,0xc3};
constexpr uint8_t kSetNameBytes[] = {0x56,0x57,0x8b,0x7c,0x24,0x0c,0x57,0x8b,0xf1,0xff,0x15,0x88,0xa3,0xd7,0x10,0x83,0xc4,0x04,0x50,0x57,0x8d,0x4e,0x08,0xe8,0x94,0x10,0xae,0xff,0x57,0x8d,0x4c,0x24,0x10,0xe8,0x0a,0x5f,0xc5,0xff,0x8b,0x00,0x5f,0x89,0x46,0x04,0x5e,0xc2,0x04,0x00};
constexpr uint8_t kReadBytes[] = {0x53,0x56,0x8b,0xf1,0x8b,0x06,0x8b,0x50,0x10,0x57,0xff,0xd2,0x8b,0x5c,0x24,0x14,0x8b,0xf8,0x2b,0x7e,0x10,0x3b,0xfb,0x73,0x1e,0x8b,0x46,0x0c,0x8b,0x4c,0x24,0x10,0x57,0x50,0x51,0xe8,0xc4,0xd6,0x40,0x00,0x01,0x7e,0x10,0x83,0xc4,0x0c,0x01,0x7e,0x0c,0x5f,0x5e,0x5b,0xc2,0x08,0x00,0x8b,0x56,0x0c,0x8b,0x44,0x24,0x10,0x53,0x52,0x50,0xe8,0xa6,0xd6,0x40,0x00,0x01,0x5e,0x10,0x01,0x5e,0x0c,0x83,0xc4,0x0c,0x5f,0x5e,0x5b,0xc2,0x08,0x00};
constexpr uint8_t kOpenBytes[] = {0x83,0xec,0x08,0x8b,0x44,0x24,0x0c,0x55,0x8b,0xe9,0x8b,0x48,0x04,0x56,0x57,0x89,0x4c,0x24,0x18};
constexpr uint8_t kSizeBytes[] = {0x8b,0x41,0x04,0x8b,0x40,0x4c,0xc3};
constexpr uint8_t kDisplayBytes[] = {0x33,0xc0,0x39,0x05,0x80,0x70,0x55,0x11,0x74,0x09,0xa1,0x58,0x8a,0x55,0x11,0x83,0xc0,0x14,0xc3};
constexpr uint8_t kLoadBytes[] = {0x6a,0xff,0x68,0x20,0x35,0xd2,0x10,0x64,0xa1,0x00,0x00,0x00,0x00,0x50,0x83,0xec,0x30,0x53,0x55,0x56,0x57};
constexpr uint8_t kLoadEndBytes[] = {0x8b,0x4c,0x24,0x44,0x64,0x89,0x0d,0x00,0x00,0x00,0x00,0x59,0x5f,0x5e,0x5d,0x5b,0x83,0xc4,0x3c,0xc2,0x0c,0x00};
constexpr uint8_t kReaderCtorBytes[] = {0x8b,0xc1,0x33,0xc9,0xc7,0x00,0xec,0x70,0xdf,0x10,0x89,0x48,0x04,0x88,0x48,0x08,0x89,0x48,0x0c,0x89,0x48,0x10,0xc3};
constexpr uint8_t kForwardBytes[] = {0x8b,0x44,0x24,0x08,0x8b,0x11,0x8b,0x52,0x0c,0x50,0x8b,0x44,0x24,0x08,0x50,0x50,0xff,0xd2,0xc2,0x08,0x00};

uintptr_t g_base = 0;
bool g_installAttempted = false;
bool g_ready = false;
bool g_loadAttempted = false;
void* g_package = nullptr;
using ReaderOpenFn = char (__thiscall*)(void*, void*);
using ReaderSizeFn = uint32_t (__thiscall*)(void*);
using FileNameCtorFn = void* (__thiscall*)(void*);
using FileNameSetFn = void (__thiscall*)(void*, const char*);
// Native LoadPackage takes THREE stack arguments and returns with ret 0xC.
using LoadPackageFn = void* (__thiscall*)(void*, void*, void*, int*);
using DisplayConfigFn = const uint8_t* (__cdecl*)();
ReaderOpenFn g_originalOpen = nullptr;
ReaderSizeFn g_originalSize = nullptr;

struct LoadContext {
    uint32_t pathId;
    notebook_assets::PackageView bytes;
    void* servedReader;
};
// Only this UI thread's synchronous load may substitute a resource. Other
// threads and later reuse of the same reader always follow native behavior.
thread_local LoadContext* g_context = nullptr;

bool Accessible(const void* ptr, size_t size, bool write = false, bool execute = false) {
    uintptr_t cursor = reinterpret_cast<uintptr_t>(ptr);
    if (!cursor || !size || size > std::numeric_limits<uintptr_t>::max() - cursor) return false;
    const uintptr_t end = cursor + size;
    while (cursor < end) {
        MEMORY_BASIC_INFORMATION info{};
        if (!VirtualQuery(reinterpret_cast<const void*>(cursor), &info, sizeof(info)) ||
            info.State != MEM_COMMIT || (info.Protect & (PAGE_GUARD | PAGE_NOACCESS))) return false;
        const DWORD p = info.Protect & 0xff;
        const bool readable = p == PAGE_READONLY || p == PAGE_READWRITE || p == PAGE_WRITECOPY ||
            p == PAGE_EXECUTE_READ || p == PAGE_EXECUTE_READWRITE || p == PAGE_EXECUTE_WRITECOPY;
        const bool writable = p == PAGE_READWRITE || p == PAGE_WRITECOPY ||
            p == PAGE_EXECUTE_READWRITE || p == PAGE_EXECUTE_WRITECOPY;
        const bool executable = p == PAGE_EXECUTE_READ || p == PAGE_EXECUTE_READWRITE ||
            p == PAGE_EXECUTE_WRITECOPY;
        if (!readable || (write && !writable) || (execute && !executable)) return false;
        const uintptr_t next = reinterpret_cast<uintptr_t>(info.BaseAddress) + info.RegionSize;
        if (next <= cursor) return false;
        cursor = next;
    }
    return true;
}

template<class T> T Read(const void* base, size_t offset = 0) {
    T value;
    std::memcpy(&value, static_cast<const uint8_t*>(base) + offset, sizeof(value));
    return value;
}

bool InImage(uintptr_t address, size_t size) {
    return address >= g_base && size <= g_imageSize &&
        address - g_base <= g_imageSize - size;
}

template<size_t N> bool Guard(const char* name, uint32_t rva, const uint8_t (&bytes)[N],
                             std::initializer_list<size_t> relocations = {}) {
    (void)relocations; // The shared profile verifies the PE HIGHLOW operands in both builds.
    if (!gameaddr::LocalMatch(g_base,rva,bytes,N)) {
        LOG("notebook package: unsupported %s bytes at source RVA %08x", name, rva);
        return false;
    }
    return true;
}

bool VtableSlot(uint32_t table, size_t slot, uint32_t target) {
    const auto* address = reinterpret_cast<const void*>(g_base + gameaddr::LocalRva(table) + slot * 4);
    return InImage(reinterpret_cast<uintptr_t>(address), 4) && Accessible(address, 4) &&
        Read<uintptr_t>(address) == g_base + gameaddr::LocalRva(target);
}

bool Preflight() {
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(g_base);
    if (!Accessible(dos, sizeof(*dos)) || dos->e_magic != IMAGE_DOS_SIGNATURE ||
        dos->e_lfanew < 0 || static_cast<uint32_t>(dos->e_lfanew) > 0x1000) return false;
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(g_base + dos->e_lfanew);
    if (!Accessible(nt, sizeof(*nt)) || nt->Signature != IMAGE_NT_SIGNATURE ||
        nt->FileHeader.Machine != IMAGE_FILE_MACHINE_I386 ||
        !gameaddr::Verified() || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR32_MAGIC) return false;
    g_imageSize = nt->OptionalHeader.SizeOfImage;
    return Guard("filename constructor", kFileNameCtor, kCtorBytes, {9,45}) &&
        Guard("filename identifier", kFileNameSetIdentifier, kSetNameBytes, {11}) &&
        Guard("reader open", kReaderOpen, kOpenBytes) &&
        Guard("reader size", kReaderGetFileSize, kSizeBytes) &&
        Guard("reader read/cursor ABI", 0x0060F7A0, kReadBytes) &&
        Guard("reader constructor/layout", 0x0060F810, kReaderCtorBytes, {6}) &&
        Guard("display configuration", kDisplayConfig, kDisplayBytes, {4,11}) &&
        Guard("package load", kLoadPackage, kLoadBytes, {3}) &&
        Guard("package load cleanup", 0x00AB3B64, kLoadEndBytes) &&
        Guard("package load forwarder/arity", 0x00AB35F0, kForwardBytes) &&
        VtableSlot(kEngineVtable, 3, kLoadPackage) &&
        VtableSlot(kReaderVtable, 1, kReaderOpen) &&
        VtableSlot(kReaderVtable, 3, 0x0060F7A0) &&
        VtableSlot(kReaderVtable, 4, kReaderGetFileSize) &&
        Accessible(reinterpret_cast<const void*>(g_base + gameaddr::LocalRva(kEngineSingleton)), 4);
}

bool IsSyntheticName(const void* name, uint32_t pathId) {
    return Accessible(name, kFileNameSize) && Read<uintptr_t>(name) == g_base + gameaddr::LocalRva(kFileNameVtable) &&
        Read<uint32_t>(name, 4) == pathId &&
        Read<uint32_t>(name, 0x1c) == sizeof(kVirtualIdentifier) - 1 &&
        Read<uint32_t>(name, 0x20) == 0x0f &&
        std::memcmp(static_cast<const uint8_t*>(name) + 0x0c, kVirtualIdentifier,
                    sizeof(kVirtualIdentifier)) == 0;
}

char __fastcall ReaderOpen(void* self, void*, void* name) {
    LoadContext* context = g_context;
    if (context) {
        // A later native Open on this object must stop receiving our file size.
        if (self == context->servedReader) context->servedReader = nullptr;
        if (!context->servedReader && IsSyntheticName(name, context->pathId) &&
            Accessible(self, 0x14, true) && Read<uintptr_t>(self) == g_base + gameaddr::LocalRva(kReaderVtable) &&
            Read<uintptr_t>(self, 4) == 0 && Read<uint8_t>(self, 8) == 0) {
            std::memcpy(static_cast<uint8_t*>(self) + 0x0c, &context->bytes.data, 4);
            const uint32_t consumed = 0;
            std::memcpy(static_cast<uint8_t*>(self) + 0x10, &consumed, 4);
            context->servedReader = self;
            return 1;
        }
    }
    return g_originalOpen(self, name);
}

uint32_t __fastcall ReaderSize(void* self, void*) {
    const LoadContext* context = g_context;
    if (context && self == context->servedReader) return static_cast<uint32_t>(context->bytes.size);
    return g_originalSize(self);
}
}

bool Install(uintptr_t base, PatchFn patch) {
    if (g_installAttempted) return g_ready && g_base == base;
    g_installAttempted = true;
    g_base = base;
    if (!base || !patch || !gameaddr::Verified() || !Preflight()) {
        LOG("notebook package: supported native ABI preflight failed; disabled");
        return false;
    }
    // Preflight every native touchpoint before either mutation. If the second
    // install fails, the first detour stays permanently disarmed and forwards.
    if (!patch(base + gameaddr::LocalRva(kReaderOpen), kOpenBytes, 7, reinterpret_cast<void*>(&ReaderOpen),
               reinterpret_cast<void**>(&g_originalOpen)) || !g_originalOpen) return false;
    if (!patch(base + gameaddr::LocalRva(kReaderGetFileSize), kSizeBytes, 6, reinterpret_cast<void*>(&ReaderSize),
               reinterpret_cast<void**>(&g_originalSize)) || !g_originalSize) return false;
    g_ready = true;
    LOG("notebook package: native reader hooks ready");
    return true;
}

bool DisplayIsWide(bool& wide) {
    if (!g_ready) return false;
    const uint8_t* display = reinterpret_cast<DisplayConfigFn>(g_base + gameaddr::LocalRva(kDisplayConfig))();
    if (!Accessible(display, 2)) return false;
    wide = display[1] != 0;
    return true;
}

bool Load() {
    if (!g_ready || g_context) return false;
    if (g_loadAttempted) return g_package != nullptr;
    // The singleton can be uninitialized during startup. Retry when Options is
    // actually opened; an engine-not-ready call does not consume the attempt.
    const void* singleton = reinterpret_cast<const void*>(g_base + gameaddr::LocalRva(kEngineSingleton));
    if (!Accessible(singleton, 4)) return false;
    void* engine = Read<void*>(singleton);
    if (!engine) return false;
    if (!Accessible(engine, 4) || Read<uintptr_t>(engine) != g_base + gameaddr::LocalRva(kEngineVtable) ||
        !VtableSlot(kEngineVtable, 3, kLoadPackage) ||
        !Guard("package load", kLoadPackage, kLoadBytes, {3})) {
        LOG("notebook package: native engine dispatch changed; load declined");
        return false;
    }
    g_loadAttempted = true;
    bool wide = false;
    if (!DisplayIsWide(wide)) {
        LOG("notebook package: display configuration unavailable");
        return false;
    }
    const auto language = fc2vr::language::DisplayLanguage();
    LOG("notebook: VR Settings language %s", fc2vr::language::languageNames[static_cast<size_t>(language)]);
    const auto bytes = notebook_assets::GetPackage(wide, language);
    if (!bytes.data || bytes.size < 13 || bytes.size > UINT32_MAX ||
        std::memcmp(bytes.data, "MAGMA", 5) != 0 || Read<uint32_t>(bytes.data, 5) != 0xAB0000CD ||
        Read<uint32_t>(bytes.data, 9) != 0x001EAB90) {
        LOG("notebook package: invalid embedded Magma package");
        return false;
    }
    alignas(4) uint8_t filename[kFileNameSize]{};
    reinterpret_cast<FileNameCtorFn>(g_base + gameaddr::LocalRva(kFileNameCtor))(filename);
    reinterpret_cast<FileNameSetFn>(g_base + gameaddr::LocalRva(kFileNameSetIdentifier))(filename, kVirtualIdentifier);
    const uint32_t pathId = Read<uint32_t>(filename, 4);
    if (!IsSyntheticName(filename, pathId)) {
        LOG("notebook package: native filename layout mismatch");
        return false;
    }
    // The native destructor is unidentified. Our short identifier is verified
    // inline (capacity 15), so there is no heap string allocation to release.
    LoadContext context{pathId, bytes, nullptr};
    g_context = &context;
    int error = -1;
    g_package = reinterpret_cast<LoadPackageFn>(g_base + gameaddr::LocalRva(kLoadPackage))(engine, filename, filename, &error);
    g_context = nullptr;
    LOG("notebook package: load=%d error=%d layout=%s bytes=%u reader=%d", g_package != nullptr,
        error, wide ? "widescreen" : "normal", static_cast<unsigned>(bytes.size), context.servedReader != nullptr);
    return g_package != nullptr;
}

const char* PageName() { return "FC2VR_PAGE"; }
}
