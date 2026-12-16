// fc2vr_dlss_host64 - the 64-bit NVIDIA NGX helper for the Far Cry 2 VR mod.
//
// Far Cry 2 is 32-bit and NGX exists only as 64-bit, so DLSS/DLAA runs in this helper process. It is the
// Dishonored VR mod's helper (src/tools/dlss_host/dlss_host.cpp, used with the author's permission) with
// its FSR backend removed, MSVC-only calls made portable for llvm-mingw, and the names changed.
// Its own credit notes are kept below unchanged.
//
// dvr_dlss_host64 - the 64-bit NVIDIA NGX helper for the Dishonored VR proxy.
//
// Dishonored is a 32-bit process and NGX (nvngx_dlss.dll) exists only as 64-bit, so DLSS
// runs here: a hidden x64 process the proxy starts (core/gfx/dlss.cpp), one D3D12 device on
// the proxy's own adapter, one DLSS feature (and so one temporal history) per eye. The
// proxy creates every shared texture and fence on its D3D11 device and duplicates the
// handles into this process; the wire contract is core/gfx/dlss_ipc.h.
//
// The route - NGX in an x64 helper, NT-handle textures, a fence pair per eye - was proven in
// a 32-bit VR mod by the BioShock VR DLSS/DLAA community fork (MIT), itself derived from
// DLSS5-Feeder (MIT) with portions from dlss5-bridge (MIT). This file is a smaller rewrite
// of that helper for one game and one client, not a copy of its code;
// the NGX call sequence (Init_with_ProjectID, capability query, preset hints, the create
// and evaluate helpers, the fault guards) follows it. See src/tools/dlss_host/NOTICE.md.
//
// This software contains source code provided by NVIDIA Corporation (the NGX SDK helper
// headers it compiles against).
//
// FSR (2026-09-27): the same helper runs AMD FSR through the FidelityFX API when the proxy asks for
// it in its Hello (dlss_ipc.h Backend): SDK 2.3.0's amd_fidelityfx_loader_dx12.dll, which loads
// amd_fidelityfx_upscaler_dx12.dll (FSR 4.1.1 on the AMD GPUs that run it - RDNA 4 - and FSR 3.1
// everywhere else); SDK 1.1.x's amd_fidelityfx_dx12.dll (FSR 3.1) is still accepted. AMD's signed
// prebuilt DLLs, MIT (third_party/ffx/LICENSE.md). One upscale context per eye on the same shared
// textures and fences as DLSS.
//
// Command line: dvr_dlss_host64.exe <game pid> --luid <high> <low> --data <dir>
// Log: <dir>\dlss_host.log (previous run: dlss_host.prev.log).
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "../../../version.h"
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_4.h>

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include <nvsdk_ngx.h>
#include <nvsdk_ngx_helpers.h>

#include "../dlss_ipc.h"


using namespace fc2vr::dlss_ipc;

namespace {

// A project-owned UUID for the SDK's custom-engine path; NVIDIA did not issue this project
// an application id.
const char kProjectId[] = "6b1f0a52-2c3e-4f7d-9a41-fc2d0e5a7b13";   // FC2VR's own
const char kEngineVersion[] = "1.0";

FILE* g_log = nullptr;
bool g_diagnostics = false;

// NGX requires a callback when its own log files are disabled.
void NVSDK_CONV DiscardNgxLog(const char*, NVSDK_NGX_Logging_Level, NVSDK_NGX_Feature) {}

void Log(const char* fmt, ...) {
    if (!g_log) return;
    SYSTEMTIME t; GetLocalTime(&t);
    char line[1024];
    va_list a; va_start(a, fmt);
    vsnprintf(line, sizeof(line), fmt, a);
    va_end(a);
    fprintf(g_log, "%02u:%02u:%02u.%03u %s\n", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, line);
    fflush(g_log);
}

const char* NgxName(NVSDK_NGX_Result r) {
    switch (r) {
    case NVSDK_NGX_Result_Success: return "Success";
    case NVSDK_NGX_Result_FAIL_FeatureNotSupported: return "FeatureNotSupported";
    case NVSDK_NGX_Result_FAIL_PlatformError: return "PlatformError";
    case NVSDK_NGX_Result_FAIL_FeatureAlreadyExists: return "FeatureAlreadyExists";
    case NVSDK_NGX_Result_FAIL_FeatureNotFound: return "FeatureNotFound";
    case NVSDK_NGX_Result_FAIL_InvalidParameter: return "InvalidParameter";
    case NVSDK_NGX_Result_FAIL_ScratchBufferTooSmall: return "ScratchBufferTooSmall";
    case NVSDK_NGX_Result_FAIL_NotInitialized: return "NotInitialized";
    case NVSDK_NGX_Result_FAIL_UnsupportedInputFormat: return "UnsupportedInputFormat";
    case NVSDK_NGX_Result_FAIL_RWFlagMissing: return "RWFlagMissing";
    case NVSDK_NGX_Result_FAIL_MissingInput: return "MissingInput";
    case NVSDK_NGX_Result_FAIL_UnableToInitializeFeature: return "UnableToInitializeFeature";
    case NVSDK_NGX_Result_FAIL_OutOfDate: return "OutOfDate (driver too old)";
    case NVSDK_NGX_Result_FAIL_OutOfGPUMemory: return "OutOfGPUMemory";
    case NVSDK_NGX_Result_FAIL_UnsupportedFormat: return "UnsupportedFormat";
    case NVSDK_NGX_Result_FAIL_UnableToWriteToAppDataPath: return "UnableToWriteToAppDataPath";
    case NVSDK_NGX_Result_FAIL_UnsupportedParameter: return "UnsupportedParameter";
    case NVSDK_NGX_Result_FAIL_Denied: return "Denied";
    case NVSDK_NGX_Result_FAIL_NotImplemented: return "NotImplemented";
    default: return NVSDK_NGX_SUCCEED(r) ? "success" : "failure";
    }
}

template <class T> void Release(T*& p) { if (p) { p->Release(); p = nullptr; } }

// ---------------------------------------------------------------------------------------
// D3D12: device, one queue, a small ring of allocators, timestamps
// ---------------------------------------------------------------------------------------
const int kRing = 3;

struct Gpu {
    ID3D12Device* dev = nullptr;
    ID3D12CommandQueue* queue = nullptr;
    ID3D12CommandAllocator* alloc[kRing] = {};
    ID3D12GraphicsCommandList* list = nullptr;
    ID3D12Fence* fence = nullptr;      // our own: allocator reuse and synchronous work
    UINT64 slotValue[kRing] = {};
    UINT64 next = 0;
    HANDLE event = nullptr;
    int slot = 0;
    ID3D12QueryHeap* stamps = nullptr;
    ID3D12Resource* readback = nullptr;   // 2 x UINT64 per slot
    UINT64 freq = 0;
    bool slotTimed[kRing] = {};
    float lastGpuMs = -1.0f;
    bool failed = false;
    char adapter[128] = "?";
} g;

bool CheckGpu(HRESULT hr, const char* operation) {
    if (SUCCEEDED(hr)) return true;
    Log("[gpu] %s failed 0x%08lx, device reason 0x%08lx", operation, (unsigned long)hr,
        (unsigned long)g.dev->GetDeviceRemovedReason());
    g.failed = true;
    return false;
}

bool WaitValue(UINT64 v, DWORD ms) {
    UINT64 done = g.fence->GetCompletedValue();
    if (done == UINT64_MAX) return CheckGpu(DXGI_ERROR_DEVICE_REMOVED, "read completion fence");
    if (done >= v) return true;
    ResetEvent(g.event);
    if (!CheckGpu(g.fence->SetEventOnCompletion(v, g.event), "observe completion fence")) return false;
    const DWORD wait = WaitForSingleObject(g.event, ms);
    done = g.fence->GetCompletedValue();
    if (done == UINT64_MAX) return CheckGpu(DXGI_ERROR_DEVICE_REMOVED, "wait for GPU completion");
    if (done >= v) return true;
    return CheckGpu(HRESULT_FROM_WIN32(wait == WAIT_FAILED ? GetLastError() : WAIT_TIMEOUT), "wait for GPU completion");
}

bool Begin() {
    g.slot = (g.slot + 1) % kRing;
    if (!WaitValue(g.slotValue[g.slot], 5000)) { Log("[gpu] allocator %d never retired", g.slot); return false; }
    if (g.slotTimed[g.slot] && g.readback && g.freq) {
        UINT64* ts = nullptr;
        D3D12_RANGE r = {g.slot * 16u, g.slot * 16u + 16u};
        if (SUCCEEDED(g.readback->Map(0, &r, (void**)&ts)) && ts) {
            const UINT64 a = ts[g.slot * 2], b = ts[g.slot * 2 + 1];
            if (b > a) g.lastGpuMs = (float)((double)(b - a) * 1000.0 / (double)g.freq);
            D3D12_RANGE none = {0, 0};
            g.readback->Unmap(0, &none);
        }
        g.slotTimed[g.slot] = false;
    }
    return CheckGpu(g.alloc[g.slot]->Reset(), "reset allocator") && CheckGpu(g.list->Reset(g.alloc[g.slot], nullptr), "reset list");
}

UINT64 End() {
    if (!CheckGpu(g.list->Close(), "close list")) return 0;
    ID3D12CommandList* l[] = {g.list};
    g.queue->ExecuteCommandLists(1, l);
    const UINT64 v = g.next + 1;
    if (!CheckGpu(g.queue->Signal(g.fence, v), "signal allocator fence")) return 0;
    g.next = g.slotValue[g.slot] = v;
    return v;
}

bool InitGpu(LUID luid) {
    IDXGIFactory4* f = nullptr;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory4), (void**)&f)) || !f) { Log("[gpu] no DXGI 1.4 factory"); return false; }
    IDXGIAdapter1* a = nullptr;
    HRESULT hr = f->EnumAdapterByLuid(luid, __uuidof(IDXGIAdapter1), (void**)&a);
    f->Release();
    if (FAILED(hr) || !a) {
        Log("[gpu] no adapter with the proxy's LUID %08lX:%08lX (0x%08lX) - refusing: a different adapter "
            "cannot open the proxy's shared textures", (unsigned long)luid.HighPart, luid.LowPart, (unsigned long)hr);
        return false;
    }
    DXGI_ADAPTER_DESC1 d = {};
    a->GetDesc1(&d);
    WideCharToMultiByte(CP_UTF8, 0, d.Description, -1, g.adapter, sizeof(g.adapter), nullptr, nullptr);
    hr = D3D12CreateDevice(a, D3D_FEATURE_LEVEL_11_0, __uuidof(ID3D12Device), (void**)&g.dev);
    a->Release();
    if (FAILED(hr)) { Log("[gpu] D3D12CreateDevice on %s failed 0x%08lX", g.adapter, (unsigned long)hr); return false; }
    Log("[gpu] device: %s, LUID %08lX:%08lX (the proxy's adapter), vendor %04X device %04X", g.adapter,
        (unsigned long)luid.HighPart, luid.LowPart, d.VendorId, d.DeviceId);

    D3D12_COMMAND_QUEUE_DESC qd = {};
    qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    if (FAILED(g.dev->CreateCommandQueue(&qd, __uuidof(ID3D12CommandQueue), (void**)&g.queue))) return false;
    for (auto& al : g.alloc)
        if (FAILED(g.dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, __uuidof(ID3D12CommandAllocator), (void**)&al)))
            return false;
    if (FAILED(g.dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, g.alloc[0], nullptr,
                                        __uuidof(ID3D12GraphicsCommandList), (void**)&g.list)))
        return false;
    g.list->Close();
    if (FAILED(g.dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, __uuidof(ID3D12Fence), (void**)&g.fence))) return false;
    g.event = CreateEventW(nullptr, FALSE, FALSE, nullptr);

    if (!g_diagnostics) return true;
    // Timestamps: optional; a device that refuses them only loses the gpuMs number.
    D3D12_QUERY_HEAP_DESC qh = {};
    qh.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
    qh.Count = kRing * 2;
    D3D12_HEAP_PROPERTIES hp = {};
    hp.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC rd = {};
    rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    rd.Width = kRing * 16;
    rd.Height = 1; rd.DepthOrArraySize = 1; rd.MipLevels = 1;
    rd.SampleDesc.Count = 1;
    rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    if (FAILED(g.dev->CreateQueryHeap(&qh, __uuidof(ID3D12QueryHeap), (void**)&g.stamps)) ||
        FAILED(g.dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                              __uuidof(ID3D12Resource), (void**)&g.readback)) ||
        FAILED(g.queue->GetTimestampFrequency(&g.freq))) {
        Release(g.stamps); Release(g.readback); g.freq = 0;
        Log("[gpu] timestamps unavailable; FrameAck.gpuMs stays -1");
    }
    return true;
}

// ---------------------------------------------------------------------------------------
// NGX
// ---------------------------------------------------------------------------------------
struct Ngx {
    bool inited = false;
    NVSDK_NGX_Parameter* params = nullptr;
    NVSDK_NGX_Result result = NVSDK_NGX_Result_Fail;
    int available = 0;
    int minDriver[2] = {};
} ngx;

bool InitNgx(const wchar_t* dataDir) {
    wchar_t exeDir[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exeDir, MAX_PATH);
    if (wchar_t* s = wcsrchr(exeDir, L'\\')) *(s + 1) = 0;
    // nvngx_dlss.dll is found next to this exe; NGX writes its own logs and cache in dataDir.
    const wchar_t* paths[2] = {exeDir, dataDir};
    NVSDK_NGX_FeatureCommonInfo info = {};
    if (!g_diagnostics) {
        info.LoggingInfo.LoggingCallback = DiscardNgxLog;
        info.LoggingInfo.DisableOtherLoggingSinks = true;
    }
    info.PathListInfo.Path = paths;
    info.PathListInfo.Length = 2;
    ngx.result = NVSDK_NGX_D3D12_Init_with_ProjectID(kProjectId, NVSDK_NGX_ENGINE_TYPE_CUSTOM, kEngineVersion,
                                                    dataDir, g.dev, &info, NVSDK_NGX_Version_API);
    Log("[ngx] Init_with_ProjectID (custom engine, API 0x%X) -> 0x%08X %s; runtime searched in %ls",
        (unsigned)NVSDK_NGX_Version_API, (unsigned)ngx.result, NgxName(ngx.result), exeDir);
    if (NVSDK_NGX_FAILED(ngx.result)) return false;
    ngx.inited = true;
    NVSDK_NGX_Parameter* caps = nullptr;
    NVSDK_NGX_Result r = NVSDK_NGX_D3D12_GetCapabilityParameters(&caps);
    if (NVSDK_NGX_FAILED(r) || !caps) { ngx.result = r; Log("[ngx] capability query failed 0x%08X", (unsigned)r); return false; }
    int needs = 0;
    caps->Get(NVSDK_NGX_Parameter_SuperSampling_Available, &ngx.available);
    caps->Get(NVSDK_NGX_Parameter_SuperSampling_NeedsUpdatedDriver, &needs);
    caps->Get(NVSDK_NGX_Parameter_SuperSampling_MinDriverVersionMajor, &ngx.minDriver[0]);
    caps->Get(NVSDK_NGX_Parameter_SuperSampling_MinDriverVersionMinor, &ngx.minDriver[1]);
    NVSDK_NGX_D3D12_DestroyParameters(caps);
    Log("[ngx] SuperSampling.Available=%d NeedsUpdatedDriver=%d MinDriver=%d.%d", ngx.available, needs,
        ngx.minDriver[0], ngx.minDriver[1]);
    if (!ngx.available) return false;
    r = NVSDK_NGX_D3D12_AllocateParameters(&ngx.params);
    if (NVSDK_NGX_FAILED(r) || !ngx.params) { ngx.result = r; Log("[ngx] AllocateParameters failed 0x%08X", (unsigned)r); return false; }
    return true;
}

// NGX faults are caught here rather than taking the helper down with an unexplained exit.
NVSDK_NGX_Result SafeCreate(NVSDK_NGX_Handle** h, NVSDK_NGX_DLSS_Create_Params* cp, DWORD* code) {
    *code = 0; return NGX_D3D12_CREATE_DLSS_EXT(g.list, 1, 1, h, ngx.params, cp);
}
NVSDK_NGX_Result SafeEvaluate(NVSDK_NGX_Handle* h, NVSDK_NGX_D3D12_DLSS_Eval_Params* ep, DWORD* code) {
    *code = 0; return NGX_D3D12_EVALUATE_DLSS_EXT(g.list, h, ngx.params, ep);
}
void SafeReleaseFeature(NVSDK_NGX_Handle* h) {
    NVSDK_NGX_D3D12_ReleaseFeature(h);
}

// ---------------------------------------------------------------------------------------
// One eye: its shared resources, fences and DLSS feature
// ---------------------------------------------------------------------------------------
uint32_t g_backend = BackendDlss;

struct Eye {
    ID3D12Resource* tex[SlotCount] = {};
    ID3D12Fence* in = nullptr;
    ID3D12Fence* out = nullptr;
    NVSDK_NGX_Handle* feature = nullptr;
    Build b = {};
    uint64_t frames = 0, failures = 0;
    double gpuSum = 0; uint64_t gpuN = 0;
} eyes[2];

void ReleaseEye(Eye& e) {
    if (e.feature) {
        // The feature may still be referenced by work in flight.
        if (g.failed || !WaitValue(g.next, 5000)) return;
        SafeReleaseFeature(e.feature);
        e.feature = nullptr;
    }
    for (auto& t : e.tex) Release(t);
    Release(e.in); Release(e.out);
}

bool OpenHandle(uint64_t value, REFIID iid, void** out, const char* what, char* why, size_t cap) {
    HANDLE h = (HANDLE)(uintptr_t)value;
    if (!h) { snprintf(why, cap, "%s handle missing", what); return false; }
    const HRESULT hr = g.dev->OpenSharedHandle(h, iid, out);
    CloseHandle(h);
    if (FAILED(hr) || !*out) { snprintf(why, cap, "OpenSharedHandle(%s) 0x%08lX", what, (unsigned long)hr); return false; }
    return true;
}

void Transition(ID3D12Resource* r, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
    D3D12_RESOURCE_BARRIER b = {};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = r;
    b.Transition.StateBefore = from;
    b.Transition.StateAfter = to;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    g.list->ResourceBarrier(1, &b);
}

bool DoBuild(const Build& b, BuildAck& ack) {
    ack.eye = b.eye;
    if (b.eye > 1) { snprintf(ack.detail, sizeof(ack.detail), "%s", "invalid eye"); return false; }
    Eye& e = eyes[b.eye];
    ReleaseEye(e);
    if (g.failed) return false;
    e = Eye{};
    e.b = b;
    static const char* kNames[SlotCount] = {"Color", "Output", "Depth", "Motion", "Bias"};
    bool ok = true;
    for (uint32_t s = 0; s < SlotCount; ++s)
        ok = OpenHandle(b.tex[s], __uuidof(ID3D12Resource), (void**)&e.tex[s], kNames[s], ack.detail, sizeof(ack.detail)) && ok;
    ok = OpenHandle(b.fenceIn, __uuidof(ID3D12Fence), (void**)&e.in, "fence in", ack.detail, sizeof(ack.detail)) && ok;
    ok = OpenHandle(b.fenceOut, __uuidof(ID3D12Fence), (void**)&e.out, "fence out", ack.detail, sizeof(ack.detail)) && ok;
    if (!ok) { Log("[eye%u] build refused: %s", b.eye, ack.detail); ReleaseEye(e); return false; }

    const bool dlaa = b.outWidth == b.width && b.outHeight == b.height;
    // The quality mode follows the per-axis ratio the proxy chose (dlss.h): 1.5 Quality,
    // 1.72 Balanced, 2 Performance, 3 Ultra Performance. Ultra Quality (1.3) is created as
    // MaxQuality with the larger render: the 310.7 runtime refuses NGX's own UltraQuality value
    // (CreateFeature 0xBAD00010 UnsupportedParameter, tools/dlss-host-tests.cpp).
    const float ratio = b.width ? (float)b.outWidth / (float)b.width : 1.0f;
    const NVSDK_NGX_PerfQuality_Value pq = dlaa ? NVSDK_NGX_PerfQuality_Value_DLAA
        : ratio < 1.6f ? NVSDK_NGX_PerfQuality_Value_MaxQuality
        : ratio < 1.85f ? NVSDK_NGX_PerfQuality_Value_Balanced
        : ratio < 2.5f ? NVSDK_NGX_PerfQuality_Value_MaxPerf : NVSDK_NGX_PerfQuality_Value_UltraPerformance;
    // Presets set explicitly (the fork's lesson: an NVIDIA App override or a swapped runtime
    // must not change what the log claims). Default K for every mode: NVIDIA's own M/L for
    // Performance/Ultra Performance cost 2.8-9.7 ms per eye at a 2750x2850 output here against
    // K's 2.0-2.2 (tools/dlss-host-test.ps1 -Cost). A nonzero proxy preset overrides all.
    // 16 (the proxy's "NVIDIA recommended per mode"): K, M for Performance, L for Ultra Performance.
    const bool perMode = b.preset == 16;
    const int pk = (b.preset > 0 && !perMode) ? b.preset : (int)NVSDK_NGX_DLSS_Hint_Render_Preset_K;
    const int pm = perMode ? (int)NVSDK_NGX_DLSS_Hint_Render_Preset_M : pk;
    const int pl = perMode ? (int)NVSDK_NGX_DLSS_Hint_Render_Preset_L : pk;
    ngx.params->Set(NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_DLAA, pk);
    ngx.params->Set(NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Quality, pk);
    ngx.params->Set(NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Balanced, pk);
    ngx.params->Set(NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Performance, pm);
    ngx.params->Set(NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_UltraPerformance, pl);
    ngx.params->Set(NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_UltraQuality, pk);
    const int preset = pq == NVSDK_NGX_PerfQuality_Value_MaxPerf ? pm : pq == NVSDK_NGX_PerfQuality_Value_UltraPerformance ? pl : pk;

    NVSDK_NGX_DLSS_Create_Params cp = {};
    cp.Feature.InWidth = b.width;
    cp.Feature.InHeight = b.height;
    cp.Feature.InTargetWidth = b.outWidth;
    cp.Feature.InTargetHeight = b.outHeight;
    cp.Feature.InPerfQualityValue = pq;
    int flags = NVSDK_NGX_DLSS_Feature_Flags_MVLowRes;   // vectors at render size
    if (b.depthInverted) flags |= NVSDK_NGX_DLSS_Feature_Flags_DepthInverted;
    if (b.autoExposure) flags |= NVSDK_NGX_DLSS_Feature_Flags_AutoExposure;
    cp.InFeatureCreateFlags = flags;
    if (!Begin()) { snprintf(ack.detail, sizeof(ack.detail), "%s", "command list unavailable"); ReleaseEye(e); return false; }
    DWORD code = 0;
    const NVSDK_NGX_Result r = SafeCreate(&e.feature, &cp, &code);
    ack.ngxResult = (uint32_t)r;
    const UINT64 v = End();
    if (!v || !WaitValue(v, 10000)) { snprintf(ack.detail, sizeof(ack.detail), "%s", "feature creation did not complete"); return false; }
    if (code || NVSDK_NGX_FAILED(r) || !e.feature) {
        snprintf(ack.detail, sizeof(ack.detail), "CreateFeature 0x%08X %s%s", (unsigned)r, NgxName(r), code ? " (fault)" : "");
        Log("[eye%u] %s, exception 0x%08lX", b.eye, ack.detail, (unsigned long)code);
        e.feature = nullptr;
        ReleaseEye(e);
        return false;
    }
    Log("[eye%u] feature ready: %ux%u -> %ux%u %s (%.2fx, perf quality %d), preset %d, flags 0x%X (MVLowRes%s%s), colour fmt %u, output fmt %u",
        b.eye, b.width, b.height, b.outWidth, b.outHeight, dlaa ? "DLAA" : "DLSS SR", ratio, (int)pq, preset, flags,
        b.depthInverted ? " DepthInverted" : "", b.autoExposure ? " AutoExposure" : "", b.colorFormat, b.outputFormat);
    ack.ok = 1;
    return true;
}

bool DoFrame(const Frame& f, FrameAck& ack) {
    ack.eye = f.eye; ack.value = f.value; ack.gpuMs = -1.0f;
    if (f.eye > 1 || !eyes[f.eye].feature) { ack.ok = 0; return false; }
    Eye& e = eyes[f.eye];
    // The proxy's copies into the inputs are ordered before this evaluate on the GPU.
    if (!CheckGpu(g.queue->Wait(e.in, f.value), "wait for eye input") || !Begin()) return false;
    const bool timed = g.stamps && g.freq;
    if (timed) g.list->EndQuery(g.stamps, D3D12_QUERY_TYPE_TIMESTAMP, g.slot * 2);
    // Shared textures arrive (and leave) in COMMON: explicit transitions, never implicit promotion
    // to UAV, which a non-simultaneous-access texture does not get.
    const D3D12_RESOURCE_STATES read = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    Transition(e.tex[Color], D3D12_RESOURCE_STATE_COMMON, read);
    Transition(e.tex[Depth], D3D12_RESOURCE_STATE_COMMON, read);
    Transition(e.tex[Motion], D3D12_RESOURCE_STATE_COMMON, read);
    if (f.useBias) Transition(e.tex[Bias], D3D12_RESOURCE_STATE_COMMON, read);
    Transition(e.tex[Output], D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    NVSDK_NGX_D3D12_DLSS_Eval_Params ep = {};
    ep.Feature.pInColor = e.tex[Color];
    ep.Feature.pInOutput = e.tex[Output];
    ep.Feature.InSharpness = f.sharpness;
    ep.pInDepth = e.tex[Depth];
    ep.pInMotionVectors = e.tex[Motion];
    // Where the proxy's vectors do not explain the image, take the current colour (dlss_gpu.h).
    ep.pInBiasCurrentColorMask = f.useBias ? e.tex[Bias] : nullptr;
    ep.InJitterOffsetX = f.jitterX;
    ep.InJitterOffsetY = f.jitterY;
    ep.InRenderSubrectDimensions.Width = e.b.width;
    ep.InRenderSubrectDimensions.Height = e.b.height;
    ep.InReset = f.reset ? 1 : 0;
    ep.InMVScaleX = f.mvScaleX;
    ep.InMVScaleY = f.mvScaleY;
    ep.InPreExposure = 1.0f;
    ep.InExposureScale = 1.0f;
    DWORD code = 0;
    const NVSDK_NGX_Result r = SafeEvaluate(e.feature, &ep, &code);
    Transition(e.tex[Color], read, D3D12_RESOURCE_STATE_COMMON);
    Transition(e.tex[Depth], read, D3D12_RESOURCE_STATE_COMMON);
    Transition(e.tex[Motion], read, D3D12_RESOURCE_STATE_COMMON);
    if (f.useBias) Transition(e.tex[Bias], read, D3D12_RESOURCE_STATE_COMMON);
    Transition(e.tex[Output], D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COMMON);
    if (timed) {
        g.list->EndQuery(g.stamps, D3D12_QUERY_TYPE_TIMESTAMP, g.slot * 2 + 1);
        g.list->ResolveQueryData(g.stamps, D3D12_QUERY_TYPE_TIMESTAMP, g.slot * 2, 2, g.readback, g.slot * 16);
        g.slotTimed[g.slot] = true;
    }
    // A reply promises that the output signal was submitted, even on an NGX refusal.
    if (!End() || !CheckGpu(g.queue->Signal(e.out, f.value), "signal eye output")) return false;
    ack.ngxResult = (uint32_t)r;
    ack.ok = (!code && NVSDK_NGX_SUCCEED(r)) ? 1 : 0;
    ack.gpuMs = g.lastGpuMs;
    ++e.frames;
    if (g.lastGpuMs >= 0) { e.gpuSum += g.lastGpuMs; ++e.gpuN; }
    if (!ack.ok) {
        ++e.failures;
        if (e.failures <= 5 || e.failures % 300 == 0)
            Log("[eye%u] evaluate refused 0x%08X %s (exception 0x%08lX), %llu refusals", f.eye, (unsigned)r, NgxName(r),
                (unsigned long)code, (unsigned long long)e.failures);
    }
    if (e.frames % 900 == 0)
        Log("[eye%u] %llu frames, %llu refused, evaluate GPU avg %.3f ms", f.eye, (unsigned long long)e.frames,
            (unsigned long long)e.failures, e.gpuN ? e.gpuSum / e.gpuN : -1.0);
    return true;
}

// ---------------------------------------------------------------------------------------
// The pipe
// ---------------------------------------------------------------------------------------
HANDLE g_pipe = INVALID_HANDLE_VALUE;

bool ReadAll(void* p, DWORD n) {
    BYTE* c = (BYTE*)p;
    while (n) {
        DWORD got = 0;
        if (!ReadFile(g_pipe, c, n, &got, nullptr) || !got) return false;
        c += got; n -= got;
    }
    return true;
}
bool WriteAll(const void* p, DWORD n) {
    DWORD put = 0;
    return WriteFile(g_pipe, p, n, &put, nullptr) && put == n;
}

int Serve(DWORD pid, LUID luid, const wchar_t* dataDir) {
    wchar_t name[96];
    _snwprintf(name, sizeof(name)/sizeof(name[0]), DVR_DLSS_PIPE_FMT, (unsigned long)pid);
    g_pipe = CreateNamedPipeW(name, PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE,
                              PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT, 1, 4096, 4096, 0, nullptr);
    if (g_pipe == INVALID_HANDLE_VALUE) { Log("[pipe] CreateNamedPipe failed %lu", GetLastError()); return 3; }
    Log("[pipe] waiting for the proxy on %ls", name);
    if (!ConnectNamedPipe(g_pipe, nullptr) && GetLastError() != ERROR_PIPE_CONNECTED) {
        Log("[pipe] ConnectNamedPipe failed %lu", GetLastError()); return 3;
    }
    Hello hello = {};
    if (!ReadAll(&hello, sizeof(hello)) || hello.magic != kMagic || hello.version != kVersion) {
        Log("[pipe] bad hello (magic %08X version %u, want v%u)", hello.magic, hello.version, kVersion);
        return 4;
    }
    if (hello.luidLow != luid.LowPart || hello.luidHigh != luid.HighPart)
        Log("[pipe] WARNING: hello LUID %08lX:%08lX differs from the command line's", (unsigned long)hello.luidHigh,
            (unsigned long)hello.luidLow);

    HelloAck ha = {};
    ha.magic = kMagic; ha.version = kVersion;
    g_backend = BackendDlss;
    Log("[host] backend DLSS (NGX)");
    const bool up = InitGpu(luid) && InitNgx(dataDir);
    ha.ok = up ? 1 : 0;
    ha.ngxResult = (uint32_t)ngx.result;
    ha.dlssAvailable = ngx.available;
    ha.driverMin[0] = (uint32_t)ngx.minDriver[0]; ha.driverMin[1] = (uint32_t)ngx.minDriver[1];
    snprintf(ha.adapter, sizeof(ha.adapter), "%s", g.adapter);
    if (!WriteAll(&ha, sizeof(ha)) || !up) { Log("[host] %s", up ? "hello ack write failed" : "not available, exiting"); return up ? 3 : 5; }

    for (;;) {
        uint8_t tag = 0;
        if (!ReadAll(&tag, 1)) { Log("[pipe] the proxy closed the pipe"); break; }
        if (tag == TagBuild) {
            Build b = {};
            BuildAck ack = {};
            if (!ReadAll(&b, sizeof(b))) break;
            DoBuild(b, ack);
            if (g.failed || !WriteAll(&ack, sizeof(ack))) break;
        } else if (tag == TagFrame) {
            Frame f = {};
            FrameAck ack = {};
            if (!ReadAll(&f, sizeof(f))) break;
            if (!DoFrame(f, ack) || !WriteAll(&ack, sizeof(ack))) break;
        } else if (tag == TagQuit) {
            Log("[pipe] quit requested");
            break;
        } else {
            Log("[pipe] unknown tag 0x%02X - desynchronised, exiting", tag);
            break;
        }
    }
    return g.failed ? 6 : 0;
}

void Shutdown() {
    // Wake the proxy before cleanup. After submission/device failure the OS
    // tears down this isolated process without releasing a feature still in use.
    if (g_pipe != INVALID_HANDLE_VALUE) { CloseHandle(g_pipe); g_pipe = INVALID_HANDLE_VALUE; }
    if (g.failed || (g.fence && !WaitValue(g.next, 3000))) return;
    for (auto& e : eyes) ReleaseEye(e);
    if (ngx.params) { NVSDK_NGX_D3D12_DestroyParameters(ngx.params); ngx.params = nullptr; }
    if (ngx.inited && g.dev) { NVSDK_NGX_D3D12_Shutdown1(g.dev); ngx.inited = false; }
    Release(g.readback); Release(g.stamps); Release(g.list);
    for (auto& a : g.alloc) Release(a);
    Release(g.fence); Release(g.queue); Release(g.dev);
    if (g.event) CloseHandle(g.event);
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    DWORD pid = 0;
    LUID luid = {};
    bool haveLuid = false;
    const wchar_t* dataDir = nullptr;
    for (int i = 1; i < argc; ++i) {
        if (!wcscmp(argv[i], L"--luid") && i + 2 < argc) {
            luid.HighPart = (LONG)wcstol(argv[i + 1], nullptr, 16);
            luid.LowPart = (DWORD)wcstoul(argv[i + 2], nullptr, 16);
            haveLuid = true; i += 2;
        } else if (!wcscmp(argv[i], L"--data") && i + 1 < argc) {
            dataDir = argv[++i];
        } else if (!wcscmp(argv[i], L"--diagnostics")) {
            g_diagnostics = true;
        } else if (!pid) {
            pid = wcstoul(argv[i], nullptr, 10);
        }
    }
    if (!pid || !haveLuid || !dataDir) {
        MessageBoxW(nullptr, L"This is the Far Cry 2 VR DLSS helper. The VR mod starts it; there is nothing to run here.",
                    L"Far Cry 2 VR DLSS helper", MB_OK | MB_ICONINFORMATION);
        return 1;
    }
    CreateDirectoryW(dataDir, nullptr);
    if (g_diagnostics) {
        wchar_t logPath[MAX_PATH], prevPath[MAX_PATH];
        _snwprintf(logPath, sizeof(logPath)/sizeof(logPath[0]), L"%ls\\dlss_host.log", dataDir);
        _snwprintf(prevPath, sizeof(prevPath)/sizeof(prevPath[0]), L"%ls\\dlss_host.prev.log", dataDir);
        MoveFileExW(logPath, prevPath, MOVEFILE_REPLACE_EXISTING);
        g_log = _wfopen(logPath, L"w");
        if (!g_log) {   // the data folder is not writable: %TEMP%
            wchar_t tmp[MAX_PATH]; GetTempPathW(MAX_PATH, tmp);
            _snwprintf(logPath, sizeof(logPath)/sizeof(logPath[0]), L"%lsfc2vr_dlss_host.log", tmp);
            g_log = _wfopen(logPath, L"w");
        }
    }
    Log("fc2vr_dlss_host64 (" FC2VR_VERSION "; build " FC2VR_BUILD_ID "), game pid %lu, IPC v%u", (unsigned long)pid, kVersion);
    const int rc = Serve(pid, luid, dataDir);
    Shutdown();
    Log("[host] exit %d", rc);
    if (g_log) fclose(g_log);
    return rc;
}
