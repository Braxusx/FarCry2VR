#include "dxdiag_startup.h"
#include "log.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <dxdiag.h>
#include <winternl.h>
#include <atomic>
#include <cstring>
#include <new>

namespace dxdiag_startup {
namespace {
constexpr GUID kProviderClass{0xa65b8071, 0x3bfe, 0x4213, {0x9a, 0x5b, 0x49, 0x1d, 0xa4, 0x46, 0x1c, 0xa7}};
constexpr GUID kProviderInterface{0x9c6b4cb0, 0x23f8, 0x49cc, {0xa3, 0xed, 0x45, 0xa5, 0x50, 0x00, 0xa6, 0xd2}};

using CreateInstance = decltype(&CoCreateInstance);
CreateInstance g_createInstance = nullptr;
DWORD g_startupThread = 0;
enum class State { Disabled, Active, Retiring };
std::atomic<State> g_state{State::Disabled};
std::atomic<unsigned> g_hits{0};
void* g_loadCookie = nullptr;

// The root lazily enumerates device and system data through its provider.
// Keep both alive in the startup thread's original COM apartment.
struct Cache {
    IDxDiagProvider* provider = nullptr;
    IDxDiagContainer* root = nullptr;
    DXDIAG_INIT_PARAMS settings{};
    HRESULT initialized = E_UNEXPECTED;
    HRESULT rootResult = E_UNEXPECTED;
};
Cache g_cache;

bool OnStartupThread() {
    return GetCurrentThreadId() == g_startupThread;
}

bool CacheActive() {
    return g_state.load(std::memory_order_acquire) == State::Active && OnStartupThread();
}

bool HoldApartment() {
    HRESULT result = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (result == RPC_E_CHANGED_MODE)
        result = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    return SUCCEEDED(result);
}

class StartupProvider final : public IDxDiagProvider {
public:
    explicit StartupProvider(IDxDiagProvider* provider) : provider_(provider) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** out) noexcept override {
        if (!out)
            return E_POINTER;
        *out = nullptr;
        if (id != IID_IUnknown && id != kProviderInterface)
            return E_NOINTERFACE;
        *out = static_cast<IDxDiagProvider*>(this);
        AddRef();
        return S_OK;
    }

    ULONG STDMETHODCALLTYPE AddRef() noexcept override {
        return InterlockedIncrement(&references_);
    }

    ULONG STDMETHODCALLTYPE Release() noexcept override {
        const ULONG count = InterlockedDecrement(&references_);
        if (!count) {
            provider_->Release();
            delete this;
        }
        return count;
    }

    HRESULT STDMETHODCALLTYPE Initialize(DXDIAG_INIT_PARAMS* params) noexcept override {
        cacheable_ = CacheActive() && params &&
            params->dwSize == sizeof(*params) && !params->pReserved;
        if (cacheable_)
            settings_ = *params;
        reuse_ = cacheable_ && g_cache.root &&
            g_cache.settings.dwDxDiagHeaderVersion == settings_.dwDxDiagHeaderVersion &&
            g_cache.settings.bAllowWHQLChecks == settings_.bAllowWHQLChecks;
        initialized_ = reuse_ ? g_cache.initialized : provider_->Initialize(params);
        cacheable_ &= SUCCEEDED(initialized_);
        return initialized_;
    }

    HRESULT STDMETHODCALLTYPE GetRootContainer(IDxDiagContainer** out) noexcept override {
        if (!out)
            return E_POINTER;
        const bool startup = CacheActive();
        if (reuse_ && startup && g_cache.root) {
            g_cache.root->AddRef();
            *out = g_cache.root;
            g_hits.fetch_add(1, std::memory_order_relaxed);
            return g_cache.rootResult;
        }
        if (reuse_) {
            // A provider retained past startup still needs its own native initialization.
            const HRESULT result = provider_->Initialize(&settings_);
            if (FAILED(result)) {
                *out = nullptr;
                return result;
            }
            reuse_ = false;
        }
        const HRESULT result = provider_->GetRootContainer(out);
        if (startup && cacheable_ && !g_cache.root && SUCCEEDED(result) && *out && HoldApartment()) {
            provider_->AddRef();
            (*out)->AddRef();
            g_cache.provider = provider_;
            g_cache.root = *out;
            g_cache.settings = settings_;
            g_cache.initialized = initialized_;
            g_cache.rootResult = result;
            LOG("startup DxDiag cache: saved the native provider and root");
        }
        return result;
    }

private:
    LONG references_ = 1;
    IDxDiagProvider* provider_;
    DXDIAG_INIT_PARAMS settings_{};
    HRESULT initialized_ = E_UNEXPECTED;
    bool cacheable_ = false;
    bool reuse_ = false;
};

HRESULT WINAPI CreateProvider(REFCLSID clsid, LPUNKNOWN outer, DWORD context, REFIID iid, LPVOID* out) {
    const HRESULT result = g_createInstance(clsid, outer, context, iid, out);
    if (SUCCEEDED(result) && CacheActive() && !outer && out && *out &&
        clsid == kProviderClass && iid == kProviderInterface) {
        if (auto* wrapper = new (std::nothrow) StartupProvider(static_cast<IDxDiagProvider*>(*out)))
            *out = static_cast<IDxDiagProvider*>(wrapper);
    }
    return result;
}

// Only systemdetection.dll's normal CoCreateInstance import is redirected.
bool HookDetector(void* module) {
    auto* base = static_cast<BYTE*>(module);
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto* pe = reinterpret_cast<const IMAGE_NT_HEADERS32*>(base + dos->e_lfanew);
    const auto& imports = pe->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!imports.VirtualAddress)
        return false;
    auto* entry = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(base + imports.VirtualAddress);
    for (; entry->Name; ++entry) {
        if (!entry->OriginalFirstThunk || _stricmp(reinterpret_cast<const char*>(base + entry->Name), "ole32.dll"))
            continue;
        auto* name = reinterpret_cast<const IMAGE_THUNK_DATA32*>(base + entry->OriginalFirstThunk);
        auto* slot = reinterpret_cast<IMAGE_THUNK_DATA32*>(base + entry->FirstThunk);
        for (; name->u1.AddressOfData; ++name, ++slot) {
            if (IMAGE_SNAP_BY_ORDINAL32(name->u1.Ordinal))
                continue;
            const auto* import = reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(base + name->u1.AddressOfData);
            if (std::strcmp(import->Name, "CoCreateInstance"))
                continue;
            const auto original = reinterpret_cast<CreateInstance>(slot->u1.Function);
            if (original == &CreateProvider)
                return true;
            if (!original || (g_createInstance && original != g_createInstance))
                return false;
            DWORD protection;
            if (!VirtualProtect(slot, sizeof(*slot), PAGE_READWRITE, &protection))
                return false;
            g_createInstance = original;
            slot->u1.Function = reinterpret_cast<ULONG_PTR>(&CreateProvider);
            VirtualProtect(slot, sizeof(*slot), protection, &protection);
            return true;
        }
    }
    return false;
}

struct LoadedDll {
    ULONG flags;
    const UNICODE_STRING* path;
    const UNICODE_STRING* name;
    void* base;
    ULONG size;
};

void NTAPI OnLoad(ULONG reason, const LoadedDll* module, void*) {
    constexpr wchar_t name[] = L"systemdetection.dll";
    constexpr int length = int(_countof(name)) - 1;
    if (reason == 1 && module->name && module->name->Length == length * sizeof(wchar_t) &&
        CompareStringOrdinal(module->name->Buffer, length, name, length, TRUE) == CSTR_EQUAL)
        HookDetector(module->base);
}
}

void Install() {
    g_startupThread = GetCurrentThreadId();
    g_state.store(State::Active, std::memory_order_release);
    using Register = LONG (NTAPI*)(ULONG, decltype(&OnLoad), void*, void**);
    const auto ntdll = GetModuleHandleW(L"ntdll.dll");
    const auto registerLoad = reinterpret_cast<Register>(GetProcAddress(ntdll, "LdrRegisterDllNotification"));
    if (registerLoad)
        registerLoad(0, OnLoad, nullptr, &g_loadCookie);
    const auto detector = GetModuleHandleW(L"systemdetection.dll");
    const bool hooked = detector && HookDetector(detector);
    LOG("startup DxDiag cache: %s", hooked ? "detector hook ready" :
        g_loadCookie ? "waiting for the detector" : "detector hook unavailable");
}

void Finish() {
    State active = State::Active;
    if (!g_state.compare_exchange_strong(active, State::Retiring))
        return;
    LOG("startup DxDiag cache: first game present, %u cached root requests", g_hits.load(std::memory_order_relaxed));
    ReleaseOnStartupThread();
}

void ReleaseOnStartupThread() {
    // Present can run on the render thread. COM is released by the game thread.
    if (g_state.load(std::memory_order_acquire) != State::Retiring || !OnStartupThread())
        return;
    g_state.store(State::Disabled, std::memory_order_release);
    if (g_loadCookie) {
        using Unregister = LONG (NTAPI*)(void*);
        const auto ntdll = GetModuleHandleW(L"ntdll.dll");
        const auto unregisterLoad = reinterpret_cast<Unregister>(GetProcAddress(ntdll, "LdrUnregisterDllNotification"));
        if (unregisterLoad)
            unregisterLoad(g_loadCookie);
        g_loadCookie = nullptr;
    }
    if (g_cache.root) {
        g_cache.root->Release();
        g_cache.provider->Release();
        g_cache = {};
        CoUninitialize();
        LOG("startup DxDiag cache: released on the startup thread");
    }
}
}
