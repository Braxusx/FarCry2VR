#include "dlss_publication.h"
#include <cstdio>
#include <utility>

namespace fc2vr::dlss {

HRESULT Publication::start(ID3D11Device* game, HANDLE helper, LogFn log) {
    helper_ = helper;
    log_ = log;
    Ptr<IDXGIDevice> dx;
    Ptr<IDXGIAdapter> adapter;
    Ptr<ID3D11Device> device;
    Ptr<ID3D11DeviceContext> context;
    HRESULT hr = game->QueryInterface(IID_PPV_ARGS(&dx));
    if (SUCCEEDED(hr)) hr = dx->GetAdapter(&adapter);
    if (SUCCEEDED(hr)) hr = D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0,
        nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context);
    if (SUCCEEDED(hr)) hr = device.As(&device_);
    if (SUCCEEDED(hr)) hr = context.As(&context_);
    if (FAILED(hr)) return hr;
    wake_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    abort_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    completed_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!wake_ || !abort_ || !completed_) return E_OUTOFMEMORY;
    thread_ = CreateThread(nullptr, 0, run, this, 0, nullptr);
    return thread_ ? S_OK : HRESULT_FROM_WIN32(GetLastError());
}

HRESULT Publication::createSurface(ID3D11Device5* game, HANDLE output, HANDLE producer,
                                   UINT width, UINT height, std::shared_ptr<Surface>& result) {
    auto surface = std::make_shared<Surface>();
    HRESULT hr = device_->OpenSharedResource1(output, IID_PPV_ARGS(&surface->scratch));
    if (SUCCEEDED(hr)) hr = device_->OpenSharedFence(producer, IID_PPV_ARGS(&surface->producer));
    D3D11_TEXTURE2D_DESC d = {};
    d.Width = width; d.Height = height; d.MipLevels = d.ArraySize = d.SampleDesc.Count = 1;
    d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    d.MiscFlags = D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_NTHANDLE;
    if (SUCCEEDED(hr)) hr = game->CreateTexture2D(&d, nullptr, &surface->image);
    Ptr<IDXGIResource1> resource;
    if (SUCCEEDED(hr)) hr = surface->image.As(&resource);
    HANDLE shared = nullptr;
    if (SUCCEEDED(hr)) hr = resource->CreateSharedHandle(nullptr, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE, nullptr, &shared);
    if (SUCCEEDED(hr)) hr = device_->OpenSharedResource1(shared, IID_PPV_ARGS(&surface->destination));
    if (shared) CloseHandle(shared);
    if (SUCCEEDED(hr)) hr = device_->CreateRenderTargetView(surface->destination.Get(), nullptr, &surface->clearView);
    if (SUCCEEDED(hr)) hr = device_->CreateFence(0, D3D11_FENCE_FLAG_SHARED, IID_PPV_ARGS(&surface->signal));
    shared = nullptr;
    if (SUCCEEDED(hr)) hr = surface->signal->CreateSharedHandle(nullptr, GENERIC_ALL, nullptr, &shared);
    if (SUCCEEDED(hr)) hr = game->OpenSharedFence(shared, IID_PPV_ARGS(&surface->ready));
    if (shared) CloseHandle(shared);
    if (SUCCEEDED(hr)) result = std::move(surface);
    return hr;
}

bool Publication::submit(const std::shared_ptr<Surface>& surface, int eye, uint64_t value, bool copy) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (cancelled_ || closing_ || count_ == capacity) return false;
        jobs_[(head_ + count_) % capacity] = {surface, eye, value, copy};
        ++count_;
    }
    SetEvent(wake_);
    return true;
}

void Publication::cancel() {
    cancelled_ = true;
    if (abort_) SetEvent(abort_);
}

void Publication::reportFailure(const char* operation, const Job& job, HRESULT hr) {
    if (!cancelled_.exchange(true) && log_) {
        char message[240];
        snprintf(message, sizeof message, "dlss: %s for eye %d frame %llu (0x%08lx, copy device 0x%08lx)",
            operation, job.eye, (unsigned long long)job.value, (unsigned long)hr, (unsigned long)device_->GetDeviceRemovedReason());
        log_(2, message);
    }
    SetEvent(abort_);
}

bool Publication::producerFinished(const Job& job) {
    if (cancelled_) return false;
    auto* fence = job.surface->producer.Get();
    UINT64 done = fence->GetCompletedValue();
    if (done < job.value) {
        HRESULT hr = fence->SetEventOnCompletion(job.value, completed_);
        if (FAILED(hr)) { reportFailure("cannot observe the helper fence", job, hr); return false; }
        HANDLE waits[] = {abort_, helper_, completed_};
        const ULONGLONG deadline = GetTickCount64() + 1000;
        for (;;) {
            const ULONGLONG now = GetTickCount64();
            const DWORD remaining = now < deadline ? static_cast<DWORD>(deadline - now) : 0;
            const DWORD wait = WaitForMultipleObjects(3, waits, FALSE, remaining);
            if (wait == WAIT_OBJECT_0) return false;
            const HRESULT waitError = wait == WAIT_FAILED ? HRESULT_FROM_WIN32(GetLastError()) : HRESULT_FROM_WIN32(WAIT_TIMEOUT);
            done = fence->GetCompletedValue();
            if (done >= job.value) break;
            if (wait == WAIT_OBJECT_0 + 2 && remaining) continue;
            reportFailure(wait == WAIT_OBJECT_0 + 1 ? "helper exited before GPU completion" : "helper GPU completion missing", job, waitError);
            return false;
        }
    }
    if (done == UINT64_MAX) { reportFailure("helper device removed", job, DXGI_ERROR_DEVICE_REMOVED); return false; }
    // Preserve cross-device visibility. The GPU can already pass this wait.
    const HRESULT hr = context_->Wait(fence, job.value);
    if (FAILED(hr)) reportFailure("completed fence wait failed", job, hr);
    return SUCCEEDED(hr);
}

DWORD WINAPI Publication::run(void* self) { static_cast<Publication*>(self)->work(); return 0; }

void Publication::work() {
    for (;;) {
        Job job = {};
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (count_) {
                job = std::move(jobs_[head_]);
                head_ = (head_ + 1) % capacity;
                --count_;
            } else if (closing_) return;
        }
        if (!job.surface) { WaitForSingleObject(wake_, INFINITE); continue; }
        auto& s = *job.surface;
        if (producerFinished(job) && job.copy) {
            context_->CopyResource(s.destination.Get(), s.scratch.Get());
            s.initialized = true;
        } else if (!s.initialized) {
            // A previously acknowledged first image can fail before it exists.
            // Later failures reuse this eye's last fully published image.
            const float black[4] = {0, 0, 0, 1};
            context_->ClearRenderTargetView(s.clearView.Get(), black);
            s.initialized = true;
        }
        // Also retire discarded jobs. This queue never depends on missing helper work.
        const HRESULT hr = context_->Signal(s.signal.Get(), job.value);
        context_->Flush();
        if (FAILED(hr)) reportFailure("local publication signal failed", job, hr);
    }
}

Publication::~Publication() {
    if (thread_) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            closing_ = true;
        }
        SetEvent(wake_);
        WaitForSingleObject(thread_, INFINITE);
        CloseHandle(thread_);
    }
    if (completed_) CloseHandle(completed_);
    if (abort_) CloseHandle(abort_);
    if (wake_) CloseHandle(wake_);
}

} // namespace fc2vr::dlss
