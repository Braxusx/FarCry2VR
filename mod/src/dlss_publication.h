#pragma once

#include <windows.h>
#include <d3d11_4.h>
#include <wrl/client.h>
#include <atomic>
#include <memory>
#include <mutex>
#include "dlss_client.h"

namespace fc2vr::dlss {

// The helper writes only its scratch image. The game reads only the published
// image, and waits only on a fence signalled by our own copy context.
class Publication {
    template<class T> using Ptr = Microsoft::WRL::ComPtr<T>;
public:
    struct Surface {
        Ptr<ID3D11Texture2D> image;
        Ptr<ID3D11Fence> ready;
        Ptr<ID3D11Texture2D> scratch, destination;
        Ptr<ID3D11RenderTargetView> clearView;
        Ptr<ID3D11Fence> producer, signal;
        bool initialized = false;   // worker only
    };

    ~Publication();
    HRESULT start(ID3D11Device* game, HANDLE helper, LogFn log);
    HRESULT createSurface(ID3D11Device5* game, HANDLE output, HANDLE producer,
                          UINT width, UINT height, std::shared_ptr<Surface>& result);
    bool submit(const std::shared_ptr<Surface>& surface, int eye, uint64_t value, bool copy);
    void cancel();
    bool failed() const { return cancelled_.load(); }

private:
    struct Job { std::shared_ptr<Surface> surface; int eye; uint64_t value; bool copy; };
    static constexpr unsigned capacity = 16;
    static DWORD WINAPI run(void* self);
    void work();
    bool producerFinished(const Job& job);
    void reportFailure(const char* operation, const Job& job, HRESULT hr);

    Ptr<ID3D11Device5> device_;
    Ptr<ID3D11DeviceContext4> context_;
    HANDLE helper_ = nullptr, thread_ = nullptr, wake_ = nullptr, abort_ = nullptr, completed_ = nullptr;
    LogFn log_ = nullptr;
    std::atomic<bool> cancelled_{false};
    std::mutex mutex_;
    Job jobs_[capacity] = {};
    unsigned head_ = 0, count_ = 0;
    bool closing_ = false;
};

} // namespace fc2vr::dlss
