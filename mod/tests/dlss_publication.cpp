// Run on Windows with the Microsoft software adapter. No NGX or headset required.
// From mod, with the same TC as build.sh:
// "$TC/i686-w64-mingw32-clang++" -std=c++17 -static -I src tests/dlss_publication.cpp src/dlss_publication.cpp src/dlss_client.cpp -ld3d11 -ldxgi -luuid -o build/test-dlss-publication.exe
// ./build/test-dlss-publication.exe
#include "dlss_publication.h"
#include "dlss_ipc.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>

using fc2vr::dlss::Publication;
using Microsoft::WRL::ComPtr;

namespace {
void require(bool ok, const char* what) {
    if (!ok) { std::fprintf(stderr, "FAIL: %s\n", what); ExitProcess(1); }
}
void check(HRESULT hr, const char* what) { require(SUCCEEDED(hr), what); }

struct Handle {
    HANDLE value = nullptr;
    ~Handle() { if (value) CloseHandle(value); }
};

struct Fixture {
    ComPtr<ID3D11Device5> game, helper;
    ComPtr<ID3D11DeviceContext4> render, writer;
    ComPtr<ID3D11Texture2D> scratch, staging;
    ComPtr<ID3D11RenderTargetView> scratchView;
    ComPtr<ID3D11Fence> producer;
    ComPtr<ID3D11Query> marker;
    Handle helperExited;
    Publication publisher;
    std::shared_ptr<Publication::Surface> eye;

    Fixture() {
        auto makeDevice = [](ComPtr<ID3D11Device5>& device, ComPtr<ID3D11DeviceContext4>& context) {
            ComPtr<ID3D11Device> d; ComPtr<ID3D11DeviceContext> c;
            check(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0,
                                    D3D11_SDK_VERSION, &d, nullptr, &c), "create WARP device");
            check(d.As(&device), "device5"); check(c.As(&context), "context4");
        };
        makeDevice(game, render); makeDevice(helper, writer);
        helperExited.value = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        require(helperExited.value != nullptr, "helper-exit event");
        check(publisher.start(game.Get(), helperExited.value, nullptr), "start publisher");

        D3D11_TEXTURE2D_DESC d = {};
        d.Width = d.Height = 4; d.MipLevels = d.ArraySize = d.SampleDesc.Count = 1;
        d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        d.BindFlags = D3D11_BIND_RENDER_TARGET;
        d.MiscFlags = D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_NTHANDLE;
        check(helper->CreateTexture2D(&d, nullptr, &scratch), "helper scratch");
        check(helper->CreateRenderTargetView(scratch.Get(), nullptr, &scratchView), "scratch RTV");
        check(helper->CreateFence(0, D3D11_FENCE_FLAG_SHARED, IID_PPV_ARGS(&producer)), "producer fence");
        ComPtr<IDXGIResource1> resource;
        check(scratch.As(&resource), "shared scratch");
        Handle texture, fence;
        check(resource->CreateSharedHandle(nullptr, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE,
                                           nullptr, &texture.value), "texture handle");
        check(producer->CreateSharedHandle(nullptr, GENERIC_ALL, nullptr, &fence.value), "fence handle");
        check(publisher.createSurface(game.Get(), texture.value, fence.value, 4, 4, eye), "publication surface");
        d.BindFlags = d.MiscFlags = 0; d.Usage = D3D11_USAGE_STAGING; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        check(game->CreateTexture2D(&d, nullptr, &staging), "readback texture");
        D3D11_QUERY_DESC q = {D3D11_QUERY_EVENT, 0};
        check(game->CreateQuery(&q, &marker), "render completion marker");
    }

    void write(const float (&rgba)[4]) {
        writer->ClearRenderTargetView(scratchView.Get(), rgba);
        writer->Flush();
    }
    void finish(uint64_t value) {
        check(writer->Signal(producer.Get(), value), "signal producer");
        writer->Flush();
    }
    void submit(uint64_t value, bool copy = true) {
        require(publisher.submit(eye, 0, value, copy), "submit publication");
        check(render->Wait(eye->ready.Get(), value), "queue game wait");
        render->CopyResource(staging.Get(), eye->image.Get());
        render->End(marker.Get());
        render->Flush();
    }
    void expect(uint32_t color) {
        const auto until = GetTickCount64() + 2500;
        HRESULT status;
        while ((status = render->GetData(marker.Get(), nullptr, 0, D3D11_ASYNC_GETDATA_DONOTFLUSH)) == S_FALSE) {
            require(GetTickCount64() < until, "game queue remained blocked"); Sleep(1);
        }
        check(status, "game GPU completion");
        D3D11_MAPPED_SUBRESOURCE data{};
        check(render->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &data), "map completed game copy");
        const auto pixel = *static_cast<const uint32_t*>(data.pData);
        render->Unmap(staging.Get(), 0);
        require(pixel == color, "published pixel");
    }
};
const float green[4] = {0, 1, 0, 1};
const float red[4] = {1, 0, 0, 1};

template<typename T> bool receive(HANDLE pipe, T& value) {
    auto* bytes = reinterpret_cast<BYTE*>(&value);
    DWORD left = sizeof(T);
    while (left) {
        DWORD moved = 0;
        if (!ReadFile(pipe, bytes, left, &moved, nullptr) || !moved) return false;
        bytes += moved; left -= moved;
    }
    return true;
}
template<typename T> bool reply(HANDLE pipe, const T& value) {
    DWORD moved = 0;
    return WriteFile(pipe, &value, sizeof(value), &moved, nullptr) && moved == sizeof(value);
}

// The real Client starts a separate process. It acknowledges the left eye and
// disappears on the right, leaving the left producer fence at zero forever.
int missingSignalHelper(unsigned long pid) {
    using namespace fc2vr::dlss_ipc;
    wchar_t name[96];
    swprintf(name, 96, DVR_DLSS_PIPE_FMT, pid);
    Handle server;
    server.value = CreateNamedPipeW(name, PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE,
        PIPE_TYPE_BYTE | PIPE_WAIT, 1, 4096, 4096, 0, nullptr);
    require(server.value != INVALID_HANDLE_VALUE, "create test helper pipe");
    require(ConnectNamedPipe(server.value, nullptr) || GetLastError() == ERROR_PIPE_CONNECTED, "connect test helper");
    Hello hello{};
    if (!receive(server.value, hello) || hello.magic != kMagic || hello.version != kVersion) return 1;
    HelloAck ready{}; ready.magic = kMagic; ready.version = kVersion; ready.ok = ready.dlssAvailable = 1;
    if (!reply(server.value, ready)) return 1;
    uint8_t tag;
    while (receive(server.value, tag)) {
        if (tag == TagBuild) {
            Build build{};
            if (!receive(server.value, build)) return 1;
            for (auto h : build.tex) CloseHandle(reinterpret_cast<HANDLE>(static_cast<uintptr_t>(h)));
            CloseHandle(reinterpret_cast<HANDLE>(static_cast<uintptr_t>(build.fenceIn)));
            CloseHandle(reinterpret_cast<HANDLE>(static_cast<uintptr_t>(build.fenceOut)));
            BuildAck ack{}; ack.eye = build.eye; ack.ok = 1;
            if (!reply(server.value, ack)) return 1;
        } else if (tag == TagFrame) {
            Frame frame{};
            if (!receive(server.value, frame)) return 1;
            if (frame.eye == 1) return 0;
            // Before acknowledging the left eye, require the entire right
            // request in the byte stream. Check full-frame UV units on both.
            struct { uint8_t bytes[1 + sizeof(Frame)]; } pending{};
            DWORD got = 0;
            if (!PeekNamedPipe(server.value, &pending, sizeof(pending), &got, nullptr, nullptr) ||
                got != sizeof(pending) || pending.bytes[0] != TagFrame) return 1;
            Frame right{};
            std::memcpy(&right, pending.bytes + 1, sizeof(right));
            if (frame.eye != 0 || right.eye != 1 || right.value != frame.value ||
                frame.mvScaleX != 8 || frame.mvScaleY != 6 || right.mvScaleX != -8 ||
                right.mvScaleY != -6 || !frame.reset || !right.reset) return 1;
            FrameAck ack{}; ack.eye = frame.eye; ack.value = frame.value; ack.ok = 1;
            if (!reply(server.value, ack)) return 1;
        } else return tag == TagQuit ? 0 : 1;
    }
    return 0;
}

void checkClientFallback() {
    using namespace fc2vr::dlss;
    Fixture f;
    wchar_t exe[MAX_PATH];
    const DWORD length = GetModuleFileNameW(nullptr, exe, MAX_PATH);
    require(length && length < MAX_PATH, "test helper path");
    Client client; StartParams params; params.hostExe = exe; params.dataDir = L".";
    char why[256]{};
    require(client.start(f.game.Get(), params, why, sizeof why), why);
    for (int eye = 0; eye < 2; ++eye)
        require(client.build(eye, 4, 4, 4, 4, DXGI_FORMAT_R8G8B8A8_UNORM, 10, why, sizeof why), why);
    auto input = [&](DXGI_FORMAT format) {
        D3D11_TEXTURE2D_DESC d{}; d.Width = 8; d.Height = 6;
        d.MipLevels = d.ArraySize = d.SampleDesc.Count = 1;
        d.Format = format; d.BindFlags = D3D11_BIND_RENDER_TARGET;
        ComPtr<ID3D11Texture2D> t; check(f.game->CreateTexture2D(&d, nullptr, &t), "game texture");
        return t;
    };
    auto color = input(DXGI_FORMAT_R8G8B8A8_UNORM), depth = input(DXGI_FORMAT_R32_FLOAT), motion = input(DXGI_FORMAT_R16G16_FLOAT);
    EyeInputs in; in.color = color.Get(); in.depth = depth.Get(); in.motion = motion.Get();
    in.sourceX = 1; in.sourceY = 1; in.sourceW = 8; in.sourceH = 6;
    EyeInputs pair[] = {in, in};
    pair[1].sourceX = 3; pair[1].mvSign = -1;
    uint64_t ticket = client.prepareStereoInputs(f.render.Get(), pair);
    require(ticket != 0, "prepare current stereo pair");
    require(client.evaluate(f.render.Get(), 0, in, why, sizeof why, ticket), "acknowledged left eye");
    require(!client.evaluate(f.render.Get(), 1, pair[1], why, sizeof why, ticket) && !client.running(), "right-eye helper exit");
    ComPtr<ID3D11RenderTargetView> native;
    check(f.game->CreateRenderTargetView(color.Get(), nullptr, &native), "normal game output");
    f.render->ClearRenderTargetView(native.Get(), green);
    const D3D11_BOX box{1,1,0,5,5,1};
    f.render->CopySubresourceRegion(f.staging.Get(), 0, 0, 0, 0, color.Get(), 0, &box);
    f.render->End(f.marker.Get()); f.render->Flush(); f.expect(0xff00ff00);
}
} // namespace

int main(int argc, char** argv) {
    if (argc > 2 && std::strcmp(argv[2], "--luid") == 0) return missingSignalHelper(std::strtoul(argv[1], nullptr, 10));
    checkClientFallback();
    {
        Fixture f;
        f.write(green); f.submit(1);
        require(f.render->GetData(f.marker.Get(), nullptr, 0, 0) == S_FALSE, "wait for the current image");
        f.finish(1); f.expect(0xff00ff00); // Signal only after submit returned to the render thread.
        f.write(red); f.finish(2); f.submit(2); f.expect(0xff0000ff); // Current frame, without a one-frame lag.
        f.write(green); f.finish(3); f.submit(3, false); f.expect(0xff0000ff); // Refused evaluate.
        f.submit(4); SetEvent(f.helperExited.value); f.expect(0xff0000ff);
        require(f.publisher.failed() && f.producer->GetCompletedValue() == 3, "exit with outstanding helper fence");
    }
    {
        Fixture f;
        f.write(red); f.submit(1); f.expect(0xff000000); // Helper stays alive but never signals.
        require(f.publisher.failed() && f.producer->GetCompletedValue() == 0, "deadline without helper exit");
        f.write(green); f.finish(1); // Even a late helper cannot overwrite the image already presented.
        Handle late; late.value = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        require(late.value != nullptr, "late completion event");
        check(f.producer->SetEventOnCompletion(1, late.value), "observe the late helper write");
        require(WaitForSingleObject(late.value, 2000) == WAIT_OBJECT_0, "late helper write finished");
        f.render->CopyResource(f.staging.Get(), f.eye->image.Get());
        f.render->End(f.marker.Get()); f.render->Flush(); f.expect(0xff000000);
    }
    {
        Fixture f;
        f.submit(1); f.submit(2); f.publisher.cancel(); f.expect(0xff000000);
        require(f.eye->ready->GetCompletedValue() == 2 && f.producer->GetCompletedValue() == 0, "retire queued waits on cancellation");
        require(!f.publisher.submit(f.eye, 0, 3, true), "reject work after cancellation");
    }
    std::puts("PASS: client fallback after orphaned eye, delayed output, refused evaluation, helper exit, missing signal, late signal and queued cancellation");
}
