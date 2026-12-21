// dlss_client.cpp - FC2VR: the Dishonored VR mod's core/gfx/dlss_client.cpp (used with permission),
// ported to llvm-mingw (portable CRT calls), namespace renamed, depth convention passed in.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d11_4.h>
#include <dxgi1_2.h>

#include "dlss_client.h"
#include "dlss_ipc.h"
#include "dlss_publication.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

namespace fc2vr::dlss {
using namespace fc2vr::dlss_ipc;

namespace {
template <class T> void rel(T*& p) { if (p) { p->Release(); p = nullptr; } }
void put(char* why, size_t cap, const char* fmt, ...) {
    if (!why || !cap) return;
    va_list a; va_start(a, fmt);
    vsnprintf(why, cap, fmt, a);
    va_end(a);
}
double now_ms() {
    static LARGE_INTEGER f = {};
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    LARGE_INTEGER t; QueryPerformanceCounter(&t);
    return (double)t.QuadPart * 1000.0 / (double)f.QuadPart;
}
const uint32_t kFrameMs = 1000;   // one eye image through the pipe; a healthy round trip is < 1 ms
} // namespace

struct Client::Eye {
    ID3D11Texture2D* tex[SlotCount] = {};
    HANDLE shared[SlotCount] = {};
    ID3D11ShaderResourceView* outSrv = nullptr;
    ID3D11Fence* in = nullptr;
    ID3D11Fence* out = nullptr;
    std::shared_ptr<Publication::Surface> published;
    HANDLE inShared = nullptr, outShared = nullptr;
    uint64_t value = 0;
    uint64_t prepared = 0;
    double prepareMs = 0;
    uint32_t w = 0, h = 0, ow = 0, oh = 0;
    DXGI_FORMAT color = DXGI_FORMAT_UNKNOWN;
    uint64_t bytes = 0;
    bool ready = false;
    bool hasHistory = false;
    // The helper reads a byte stream. Keep the wire format identical, with
    // no struct padding between the one-byte tag and its frame.
    static constexpr size_t packetBytes = 1 + sizeof(Frame);
    void encode(uint8_t* packet, int e, const EyeInputs& in) const;
    HRESULT writeInputs(ID3D11DeviceContext4* ctx, const EyeInputs& inputs);
};

void Client::say(int level, const char* fmt, ...) {
    if (!log_) return;
    char line[512];
    va_list a; va_start(a, fmt);
    vsnprintf(line, sizeof(line), fmt, a);
    va_end(a);
    log_(level, line);
}

void Client::fail(const char* fmt, ...) {
    char line[512];
    va_list a; va_start(a, fmt);
    vsnprintf(line, sizeof(line), fmt, a);
    va_end(a);
    say(2, "dlss: transport failed (%s, game device 0x%08lx) - switching to the normal eye images", line,
        (unsigned long)(dev_ ? dev_->GetDeviceRemovedReason() : S_OK));
    disconnect(true);
}

bool Client::running() const { return running_; }

bool Client::send(const void* p, uint32_t n, uint32_t ms) {
    const BYTE* c = (const BYTE*)p;
    while (n) {
        OVERLAPPED o = {};
        o.hEvent = (HANDLE)event_;
        ResetEvent(o.hEvent);
        DWORD moved = 0;
        if (!WriteFile((HANDLE)pipe_, c, n, &moved, &o)) {
            if (GetLastError() != ERROR_IO_PENDING) return false;
            HANDLE w[2] = {(HANDLE)event_, (HANDLE)process_};
            if (WaitForMultipleObjects(2, w, FALSE, ms) != WAIT_OBJECT_0) {
                CancelIoEx((HANDLE)pipe_, &o); GetOverlappedResult((HANDLE)pipe_, &o, &moved, TRUE); return false;
            }
            if (!GetOverlappedResult((HANDLE)pipe_, &o, &moved, FALSE)) return false;
        }
        if (!moved) return false;
        c += moved; n -= moved;
    }
    return true;
}

bool Client::recv(void* p, uint32_t n, uint32_t ms) {
    BYTE* c = (BYTE*)p;
    while (n) {
        OVERLAPPED o = {};
        o.hEvent = (HANDLE)event_;
        ResetEvent(o.hEvent);
        DWORD moved = 0;
        if (!ReadFile((HANDLE)pipe_, c, n, &moved, &o)) {
            if (GetLastError() != ERROR_IO_PENDING) return false;
            HANDLE w[2] = {(HANDLE)event_, (HANDLE)process_};
            if (WaitForMultipleObjects(2, w, FALSE, ms) != WAIT_OBJECT_0) {
                CancelIoEx((HANDLE)pipe_, &o); GetOverlappedResult((HANDLE)pipe_, &o, &moved, TRUE); return false;
            }
            if (!GetOverlappedResult((HANDLE)pipe_, &o, &moved, FALSE)) return false;
        }
        if (!moved) return false;
        c += moved; n -= moved;
    }
    return true;
}

bool Client::start(ID3D11Device* dev, const StartParams& sp, char* why, size_t cap) {
    stop();
    log_ = sp.log;
    if (!dev || !sp.hostExe || !sp.dataDir) { put(why, cap, "no device or paths"); return false; }
    if (GetFileAttributesW(sp.hostExe) == INVALID_FILE_ATTRIBUTES) { put(why, cap, "helper %ls not found", sp.hostExe); return false; }
    ID3D11Device5* d5 = nullptr;
    if (FAILED(dev->QueryInterface(__uuidof(ID3D11Device5), (void**)&d5)) || !d5) {
        put(why, cap, "ID3D11Device5 unavailable (shared fences need Windows 10 1703+)"); return false;
    }
    dev_ = dev; dev_->AddRef(); dev5_ = d5;
    // The adapter the helper must use: the one these textures live on.
    LUID luid = {};
    {
        IDXGIDevice* dx = nullptr; IDXGIAdapter* ad = nullptr;
        if (SUCCEEDED(dev->QueryInterface(__uuidof(IDXGIDevice), (void**)&dx)) && dx && SUCCEEDED(dx->GetAdapter(&ad)) && ad) {
            DXGI_ADAPTER_DESC d = {}; ad->GetDesc(&d); luid = d.AdapterLuid;
        }
        rel(ad); rel(dx);
    }
    if (!luid.LowPart && !luid.HighPart) { put(why, cap, "cannot read the device's adapter LUID"); stop(); return false; }

    // A job with KILL_ON_JOB_CLOSE: the helper cannot outlive the game, even a crashed one.
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    if (job) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION li = {};
        li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(job, JobObjectExtendedLimitInformation, &li, sizeof(li));
    }
    job_ = job;
    const DWORD pid = GetCurrentProcessId();
    wchar_t cmd[1024], dir[MAX_PATH];
    _snwprintf(cmd, sizeof(cmd)/sizeof(cmd[0]), L"\"%ls\" %lu --luid %lX %lX --data \"%ls\"%ls", sp.hostExe, (unsigned long)pid,
                 (unsigned long)luid.HighPart, (unsigned long)luid.LowPart, sp.dataDir, sp.diagnostics ? L" --diagnostics" : L"");
    wcsncpy(dir, sp.hostExe, MAX_PATH - 1); dir[MAX_PATH - 1] = 0;
    if (wchar_t* s = wcsrchr(dir, L'\\')) *s = 0;
    { char u[1100]; WideCharToMultiByte(CP_UTF8, 0, cmd, -1, u, sizeof u, nullptr, nullptr); say(0, "dlss: helper command line: %s", u); }
    STARTUPINFOW si = {}; si.cb = sizeof(si);
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessW(sp.hostExe, cmd, nullptr, nullptr, FALSE, CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr, dir, &si, &pi)) {
        put(why, cap, "CreateProcess(helper) failed %lu", GetLastError()); stop(); return false;
    }
    if (job && !AssignProcessToJobObject(job, pi.hProcess))
        say(1, "dlss: the helper could not join the kill-on-close job (%lu); it is still stopped on exit", GetLastError());
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    process_ = pi.hProcess;
    event_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    say(0, "dlss: helper started, pid %lu, adapter LUID %08lX:%08lX", (unsigned long)pi.dwProcessId,
        (unsigned long)luid.HighPart, (unsigned long)luid.LowPart);

    wchar_t name[96];
    _snwprintf(name, sizeof(name)/sizeof(name[0]), DVR_DLSS_PIPE_FMT, (unsigned long)pid);
    const double t0 = now_ms();
    HANDLE pipe = INVALID_HANDLE_VALUE;
    while (now_ms() - t0 < sp.timeoutMs) {
        pipe = CreateFileW(name, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
        if (pipe != INVALID_HANDLE_VALUE) break;
        if (WaitForSingleObject(pi.hProcess, 0) == WAIT_OBJECT_0) {
            DWORD code = 0; GetExitCodeProcess(pi.hProcess, &code);
            put(why, cap, "the helper exited (code %lu) before opening its pipe; see its dlss_host.log", code); stop(); return false;
        }
        if (GetLastError() == ERROR_PIPE_BUSY) WaitNamedPipeW(name, 50); else Sleep(10);
    }
    if (pipe == INVALID_HANDLE_VALUE) { put(why, cap, "no pipe from the helper in %u ms", sp.timeoutMs); stop(); return false; }
    pipe_ = pipe;

    Hello hello = {kMagic, kVersion, pid, luid.LowPart, luid.HighPart, sp.backend, sp.fsrVersion};
    backend_ = sp.backend;
    runtime_[0] = offered_[0] = 0;
    HelloAck ack = {};
    if (!send(&hello, sizeof(hello), sp.timeoutMs) || !recv(&ack, sizeof(ack), sp.timeoutMs)) {
        put(why, cap, "handshake with the helper failed (it may have exited; see its dlss_host.log)"); stop(); return false;
    }
    if (ack.magic != kMagic || ack.version != kVersion) { put(why, cap, "helper speaks IPC v%u, the proxy v%u", ack.version, kVersion); stop(); return false; }
    snprintf(adapter_, sizeof(adapter_), "%s", ack.adapter);
    snprintf(runtime_, sizeof(runtime_), "%s", ack.runtime);
    snprintf(offered_, sizeof(offered_), "%s", ack.offered);
    if (!ack.ok && sp.backend == BackendFsr) {
        put(why, cap, "FSR refused on %s - no FidelityFX API DLL beside the helper, or it offers no upscaler on this "
            "GPU (see its dlss_host.log)", ack.adapter);
        stop(); return false;
    }
    if (!ack.ok) {
        if (ack.driverMin[0])
            put(why, cap, "NGX refused on %s (0x%08X, DLSS available %d, needs driver %u.%u or newer)", ack.adapter,
                ack.ngxResult, ack.dlssAvailable, ack.driverMin[0], ack.driverMin[1]);
        else
            put(why, cap, "NGX refused on %s (0x%08X, DLSS available %d) - DLSS needs an NVIDIA RTX GPU", ack.adapter,
                ack.ngxResult, ack.dlssAvailable);
        stop(); return false;
    }
    publication_ = new Publication();
    const HRESULT publicationHr = publication_->start(dev, pi.hProcess, log_);
    if (FAILED(publicationHr)) {
        put(why, cap, "cannot create the eye publication device (0x%08lx)", (unsigned long)publicationHr);
        stop(); return false;
    }
    running_ = true;
    if (sp.backend == BackendFsr)
        say(0, "dlss: helper ready on %s in %.0f ms - AMD %s through the FidelityFX API (the runtime offers: %s)", ack.adapter,
            now_ms() - t0, ack.runtime, ack.offered);
    else
        say(0, "dlss: helper ready on %s in %.0f ms (NGX 0x%08X, DLSS available)", ack.adapter, now_ms() - t0, ack.ngxResult);
    return true;
}

void Client::release_eye(int e) {
    Eye* eye = eyes_[e];
    if (!eye) return;
    for (int s = 0; s < SlotCount; ++s) {
        rel(eye->tex[s]);
        if (eye->shared[s]) CloseHandle(eye->shared[s]);
    }
    rel(eye->outSrv); rel(eye->in); rel(eye->out);
    if (eye->inShared) CloseHandle(eye->inShared);
    if (eye->outShared) CloseHandle(eye->outShared);
    bytes_ -= eye->bytes;
    delete eye;
    eyes_[e] = nullptr;
}

bool Client::built(int e, uint32_t w, uint32_t h, uint32_t ow, uint32_t oh, DXGI_FORMAT c) const {
    const Eye* eye = (e == 0 || e == 1) ? eyes_[e] : nullptr;
    return running_ && eye && eye->ready && eye->w == w && eye->h == h && eye->ow == ow && eye->oh == oh && eye->color == c;
}

bool Client::build(int e, uint32_t w, uint32_t h, uint32_t ow, uint32_t oh, DXGI_FORMAT colorFormat, int preset,
                   char* why, size_t cap, bool depthInverted, bool autoExposure) {
    if (!running_) { put(why, cap, "helper not running"); return false; }
    if ((e != 0 && e != 1) || !w || !h || ow < w || oh < h) { put(why, cap, "invalid eye %d or size %ux%u -> %ux%u", e, w, h, ow, oh); return false; }
    release_eye(e);
    Eye* eye = new Eye();
    eyes_[e] = eye;
    eye->w = w; eye->h = h; eye->ow = ow; eye->oh = oh; eye->color = colorFormat;
    ID3D11Device5* d5 = (ID3D11Device5*)dev5_;

    // Every object is created here and duplicated INTO the helper (dlss_ipc.h).
    auto make = [&](int slot, uint32_t tw, uint32_t th, DXGI_FORMAT f, UINT bind) -> bool {
        D3D11_TEXTURE2D_DESC d = {};
        d.Width = tw; d.Height = th; d.MipLevels = 1; d.ArraySize = 1; d.Format = f;
        d.SampleDesc.Count = 1; d.Usage = D3D11_USAGE_DEFAULT; d.BindFlags = bind;
        d.MiscFlags = D3D11_RESOURCE_MISC_SHARED_NTHANDLE | D3D11_RESOURCE_MISC_SHARED;
        HRESULT hr = dev_->CreateTexture2D(&d, nullptr, &eye->tex[slot]);
        if (FAILED(hr)) { put(why, cap, "shared texture %d (%ux%u fmt %d) 0x%08lX", slot, tw, th, (int)f, (unsigned long)hr); return false; }
        IDXGIResource1* r = nullptr;
        hr = eye->tex[slot]->QueryInterface(__uuidof(IDXGIResource1), (void**)&r);
        if (SUCCEEDED(hr)) hr = r->CreateSharedHandle(nullptr, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE, nullptr, &eye->shared[slot]);
        rel(r);
        if (FAILED(hr)) { put(why, cap, "CreateSharedHandle(texture %d) 0x%08lX", slot, (unsigned long)hr); return false; }
        const uint64_t bpp = f == DXGI_FORMAT_R8_UNORM ? 1 : (f == DXGI_FORMAT_R32_FLOAT || f == DXGI_FORMAT_R16G16_FLOAT || f == DXGI_FORMAT_B8G8R8A8_UNORM ||
                              f == DXGI_FORMAT_R8G8B8A8_UNORM) ? 4 : 8;
        eye->bytes += (uint64_t)tw * th * bpp;
        bytes_ += (uint64_t)tw * th * bpp;
        return true;
    };
    // Output: R8G8B8A8 is the UAV format every D3D11/D3D12 GPU can store to.
    const DXGI_FORMAT outFmt = DXGI_FORMAT_R8G8B8A8_UNORM;
    bool ok = make(Color, w, h, colorFormat, D3D11_BIND_SHADER_RESOURCE) &&
              make(Output, ow, oh, outFmt, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS) &&
              make(Depth, w, h, DXGI_FORMAT_R32_FLOAT, D3D11_BIND_SHADER_RESOURCE) &&
              make(Motion, w, h, DXGI_FORMAT_R16G16_FLOAT, D3D11_BIND_SHADER_RESOURCE) &&
              make(Bias, w, h, DXGI_FORMAT_R8_UNORM, D3D11_BIND_SHADER_RESOURCE);
    if (ok) {
        HRESULT hr = d5->CreateFence(0, D3D11_FENCE_FLAG_SHARED, __uuidof(ID3D11Fence), (void**)&eye->in);
        if (SUCCEEDED(hr)) hr = d5->CreateFence(0, D3D11_FENCE_FLAG_SHARED, __uuidof(ID3D11Fence), (void**)&eye->out);
        if (SUCCEEDED(hr)) hr = eye->in->CreateSharedHandle(nullptr, GENERIC_ALL, nullptr, &eye->inShared);
        if (SUCCEEDED(hr)) hr = eye->out->CreateSharedHandle(nullptr, GENERIC_ALL, nullptr, &eye->outShared);
        if (FAILED(hr)) { put(why, cap, "shared fence 0x%08lX", (unsigned long)hr); ok = false; }
    }
    if (ok) {
        HRESULT hr = publication_->createSurface(d5, eye->shared[Output], eye->outShared, ow, oh, eye->published);
        if (SUCCEEDED(hr)) hr = dev_->CreateShaderResourceView(eye->published->image.Get(), nullptr, &eye->outSrv);
        if (FAILED(hr)) { put(why, cap, "published eye image 0x%08lx", (unsigned long)hr); ok = false; }
        else { const uint64_t size = (uint64_t)ow * oh * 4; eye->bytes += size; bytes_ += size; }
    }
    Build b = {};
    b.eye = (uint32_t)e; b.width = w; b.height = h; b.outWidth = ow; b.outHeight = oh;
    b.colorFormat = (uint32_t)colorFormat; b.outputFormat = (uint32_t)outFmt;
    b.depthInverted = depthInverted ? 1 : 0; b.autoExposure = autoExposure ? 1 : 0; b.preset = preset;
    auto dup = [&](HANDLE h, uint64_t* out) -> bool {
        HANDLE there = nullptr;
        if (!DuplicateHandle(GetCurrentProcess(), h, (HANDLE)process_, &there, 0, FALSE, DUPLICATE_SAME_ACCESS)) {
            put(why, cap, "DuplicateHandle into the helper failed %lu", GetLastError()); return false;
        }
        *out = (uint64_t)(uintptr_t)there;
        return true;
    };
    for (int s = 0; ok && s < SlotCount; ++s) ok = dup(eye->shared[s], &b.tex[s]);
    ok = ok && dup(eye->inShared, &b.fenceIn) && dup(eye->outShared, &b.fenceOut);
    if (!ok) { release_eye(e); return false; }   // handles already inside the helper die with its eye rebuild or exit
    const uint8_t tag = TagBuild;
    BuildAck ack = {};
    if (!send(&tag, 1, 5000) || !send(&b, sizeof(b), 5000) || !recv(&ack, sizeof(ack), 35000)) {
        release_eye(e); fail("eye %d build: no answer from the helper", e); put(why, cap, "the helper stopped answering"); return false;
    }
    if (!ack.ok) { put(why, cap, "the helper refused eye %d: %s (NGX 0x%08X)", e, ack.detail, ack.ngxResult); release_eye(e); return false; }
    eye->ready = true;
    say(0, "dlss: eye %d ready, %ux%u -> %ux%u (%s), colour format %d, %.1f MiB shared", e, w, h, ow, oh,
        backend_ == BackendFsr ? ((w == ow && h == oh) ? "FSR native AA" : "FSR upscale")
                               : ((w == ow && h == oh) ? "DLAA" : "DLSS Super Resolution"),
        (int)colorFormat, (double)bytes_ / (1024.0 * 1024.0));
    return true;
}

void Client::Eye::encode(uint8_t* packet, int e, const EyeInputs& in) const {
    Frame f = {};
    f.eye = (uint32_t)e; f.value = value; f.reset = in.reset || !hasHistory;
    f.jitterX = in.jitterX; f.jitterY = in.jitterY;
    f.mvScaleX = in.mvSign * float(in.sourceW ? in.sourceW : w);
    f.mvScaleY = in.mvSign * float(in.sourceH ? in.sourceH : h);
    f.sharpness = in.sharpness;
    f.useBias = in.bias ? 1u : 0u;
    f.frameTimeMs = in.frameTimeMs; f.fovY = in.fovY; f.metersPerUnit = in.metersPerUnit;
    packet[0] = TagFrame;
    memcpy(packet + 1, &f, sizeof(f));
}

HRESULT Client::Eye::writeInputs(ID3D11DeviceContext4* ctx, const EyeInputs& inputs) {
    if ((inputs.sourceW || inputs.sourceH) &&
        (w > inputs.sourceW || h > inputs.sourceH ||
         inputs.sourceX > inputs.sourceW - w || inputs.sourceY > inputs.sourceH - h))
        return E_INVALIDARG;
    auto copy=[&](ID3D11Texture2D* dest, ID3D11Texture2D* source) {
        if (!inputs.sourceW) { ctx->CopyResource(dest,source); return; }
        const D3D11_BOX box{inputs.sourceX,inputs.sourceY,0,inputs.sourceX+w,inputs.sourceY+h,1};
        ctx->CopySubresourceRegion(dest,0,0,0,0,source,0,&box);
    };
    copy(tex[Color],inputs.color);
    copy(tex[Depth],inputs.depth);
    copy(tex[Motion],inputs.motion);
    if (inputs.bias) copy(tex[Bias],inputs.bias);
    if (inputs.afterCopy) inputs.afterCopy(ctx);
    return ctx->Signal(in, ++value);
}

uint64_t Client::prepareStereoInputs(ID3D11DeviceContext* ctx, const EyeInputs (&inputs)[2]) {
    if (!running_ || !ctx || publication_->failed()) return 0;
    for (int e = 0; e < 2; ++e) {
        if (!eyes_[e] || !eyes_[e]->ready || !inputs[e].color || !inputs[e].depth || !inputs[e].motion) return 0;
    }
    const double start = now_ms();
    Microsoft::WRL::ComPtr<ID3D11DeviceContext4> c4;
    if (FAILED(ctx->QueryInterface(IID_PPV_ARGS(&c4)))) return 0;
    const uint64_t ticket = ++inputTicket_;
    for (int e = 0; e < 2; ++e) {
        const HRESULT hr = eyes_[e]->writeInputs(c4.Get(), inputs[e]);
        if (FAILED(hr)) { fail("stereo input signal 0x%08lx", (unsigned long)hr); return 0; }
        eyes_[e]->prepared = ticket;
    }
    ctx->Flush();
    // Both fences have been submitted. Queue right behind left now, so
    // the helper can start work while we publish and composite the left eye.
    uint8_t pair[2 * Eye::packetBytes];
    eyes_[0]->encode(pair, 0, inputs[0]);
    eyes_[1]->encode(pair + Eye::packetBytes, 1, inputs[1]);
    if (!send(pair, sizeof(pair), kFrameMs)) { fail("stereo frame request failed"); return 0; }
    eyes_[0]->prepareMs = eyes_[1]->prepareMs = (now_ms() - start) * 0.5;
    return ticket;
}

bool Client::evaluate(ID3D11DeviceContext* ctx, int e, const EyeInputs& in, char* why, size_t cap, uint64_t prepared) {
    if (!running_) { put(why, cap, "helper not running"); return false; }
    if (publication_->failed()) { fail("previous eye did not finish"); put(why, cap, "eye publication failed"); return false; }
    Eye* eye = (e == 0 || e == 1) ? eyes_[e] : nullptr;
    if (!eye || !eye->ready) { put(why, cap, "eye %d not built", e); return false; }
    if (!ctx || !in.color || !in.depth || !in.motion) { put(why, cap, "missing input"); return false; }
    ID3D11DeviceContext4* c4 = nullptr;
    if (FAILED(ctx->QueryInterface(__uuidof(ID3D11DeviceContext4), (void**)&c4)) || !c4) { put(why, cap, "ID3D11DeviceContext4 unavailable"); return false; }
    const double t0 = now_ms();
    HRESULT hr = S_OK;
    if (prepared != eye->prepared) {
        c4->Release(); fail("stale stereo request"); put(why, cap, "stale stereo ticket"); return false;
    }
    const bool inputsReady = prepared != 0;
    if (!inputsReady) {
        hr = eye->writeInputs(c4, in);
        ctx->Flush();
        if (FAILED(hr)) { c4->Release(); fail("Signal(in) 0x%08lX", (unsigned long)hr); put(why, cap, "signal failed"); return false; }
    }
    eye->prepared = 0;
    const uint64_t v = eye->value;
    uint8_t packet[Eye::packetBytes];
    if (!inputsReady) eye->encode(packet, e, in);
    FrameAck ack = {};
    if ((!inputsReady && !send(packet, sizeof(packet), kFrameMs)) || !recv(&ack, sizeof(ack), kFrameMs)) {
        c4->Release(); fail("eye %d frame %llu: the helper did not answer in %u ms", e, (unsigned long long)v, kFrameMs);
        put(why, cap, "the helper stopped answering"); return false;
    }
    if (ack.eye != (uint32_t)e || ack.value != v) {
        c4->Release(); fail("eye %d frame %llu: answer for eye %u frame %llu (desynchronised)", e, (unsigned long long)v, ack.eye,
                            (unsigned long long)ack.value);
        put(why, cap, "desynchronised"); return false;
    }
    // Only the local publisher can release this wait. It also retires a frame if
    // the helper disappears after its ack. No CPU wait for the GPU on this thread.
    if (!publication_->submit(eye->published, e, v, ack.ok != 0)) {
        c4->Release(); fail("eye publication stopped or queue full"); put(why, cap, "eye publication unavailable"); return false;
    }
    hr = c4->Wait(eye->published->ready.Get(), v);
    c4->Release();
    if (FAILED(hr)) { fail("Wait(out) 0x%08lX", (unsigned long)hr); put(why, cap, "wait failed"); return false; }
    const double ms = now_ms() - t0 + (inputsReady ? eye->prepareMs : 0);
    stats.cpuMsSum[e] += ms;
    if (ms > stats.cpuMsMax[e]) stats.cpuMsMax[e] = ms;
    if (ack.gpuMs >= 0) { stats.gpuMsSum[e] += ack.gpuMs; ++stats.gpuN[e]; }
    eye->hasHistory = ack.ok != 0;
    if (!ack.ok) { ++stats.refused[e]; put(why, cap, "%s refused the evaluate (0x%08X)", backend_ == BackendFsr ? "FSR" : "NGX", ack.ngxResult); return false; }
    ++stats.frames[e];
    return true;
}

ID3D11ShaderResourceView* Client::output(int e) const {
    return (e == 0 || e == 1) && eyes_[e] ? eyes_[e]->outSrv : nullptr;
}
ID3D11Texture2D* Client::output_texture(int e) const {
    return (e == 0 || e == 1) && eyes_[e] && eyes_[e]->published ? eyes_[e]->published->image.Get() : nullptr;
}

void Client::stop() {
    disconnect(false);
}

void Client::disconnect(bool failed) {
    const bool was = running_ || process_;
    running_ = false;
    if (failed && publication_) publication_->cancel();
    if (pipe_) {
        const uint8_t tag = TagQuit;
        if (!failed && event_) send(&tag, 1, 200);
        CloseHandle((HANDLE)pipe_);
        pipe_ = nullptr;
    }
    delete publication_;
    publication_ = nullptr;
    if (process_) {
        // On a broken transport the scratch textures are already isolated. No
        // graceful shutdown delay on the game's render thread in that case.
        if (WaitForSingleObject((HANDLE)process_, failed ? 0 : 3000) != WAIT_OBJECT_0) {
            if (!failed) say(1, "dlss: the helper did not exit in 3 s - terminating it");
            TerminateProcess((HANDLE)process_, 0xD155);
            if (!failed) WaitForSingleObject((HANDLE)process_, 1000);
        }
        CloseHandle((HANDLE)process_);
        process_ = nullptr;
    }
    // The helper owns its own references to scratch. It has no handle to a published image.
    release_eye(0); release_eye(1);
    if (job_) { CloseHandle((HANDLE)job_); job_ = nullptr; }
    if (event_) { CloseHandle((HANDLE)event_); event_ = nullptr; }
    if (dev5_) { ((ID3D11Device5*)dev5_)->Release(); dev5_ = nullptr; }
    rel(dev_);
    if (was) say(0, "dlss: helper stopped");
}

} // namespace fc2vr::dlss
