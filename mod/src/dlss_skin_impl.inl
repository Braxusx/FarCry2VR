#include "dlss_skin.h"
#include "dlss_skin_shader.h"

#include <atomic>
#include <unordered_map>

namespace dlss_skin {
namespace {
using namespace dlss_skin_shader;
template<class T> void Release(T*& p) { if (p) { p->Release(); p = nullptr; } }

constexpr unsigned PaletteBytes = 48 * 48, CameraBytes = 1008, MaxWorldBytes = 512;
constexpr unsigned MaxProviders = 384, MaxPoses = 512, MaxPixelBytes = 32 * 1024 * 1024;
std::atomic<bool> enabled{false};
SRWLOCK lock = SRWLOCK_INIT;
struct VertexShader { ID3D10VertexShader* variant; NativeLayout layout; };
struct PixelShader { ID3D10PixelShader* variant = nullptr; Bytes code; };
struct ConstantUpload {
    unsigned bytes = 0;
    bool valid = false;
    std::array<uint8_t, PaletteBytes> data{};
};
std::unordered_map<ID3D10VertexShader*, VertexShader> vertices;
std::unordered_map<ID3D10PixelShader*, PixelShader> pixels;
std::unordered_map<ID3D10Buffer*, ConstantUpload> uploads;
size_t pixelBytes = 0;
ID3DBlob* pixelDonor = nullptr;

struct SkinKey {
    uint64_t handle = 0, subset = 0;
    bool operator==(const SkinKey& k) const { return handle == k.handle && subset == k.subset; }
};
struct NativeProvider {
    SkinKey key;
    uint64_t hash = 0;
    bool valid = false;
    std::array<uint8_t, PaletteBytes> pose{};
};
struct DrawKey {
    SkinKey skin;
    uintptr_t indexBuffer;
    UINT count, first, indexOffset, layout;
    INT base;
    bool operator==(const DrawKey& k) const {
        return skin == k.skin && indexBuffer == k.indexBuffer && count == k.count && first == k.first &&
               indexOffset == k.indexOffset && layout == k.layout && base == k.base;
    }
};
struct DrawHash {
    size_t operator()(const DrawKey& key) const {
        return size_t(key.skin.handle ^ (key.skin.handle >> 32) ^ (key.skin.subset * 0x9e3779b1u) ^
                      key.indexBuffer ^ (key.first * 31) ^ key.count);
    }
};
struct Pose {
    std::array<uint8_t, MaxWorldBytes> world{};
    std::array<uint8_t, CameraBytes> camera{};
    std::array<uint8_t, PaletteBytes> skin{};
    uint32_t frame = NoPreviousFrame;
    bool ambiguous = false;
};
struct MotionTexture {
    ID3D10RenderTargetView* rtv = nullptr;
    ID3D10ShaderResourceView* srv = nullptr;
    unsigned width = 0, height = 0;
    bool wrote = false;
};
struct Eye {
    std::unordered_map<DrawKey, Pose, DrawHash> poses;
    MotionTexture texture;
    unsigned providers = 0, indexed = 0, draws = 0, matches = 0, writes = 0;
};
Eye eyes[2];
struct Renderer {
    ID3D10Device* device = nullptr;
    ID3D10VertexShader* vs = nullptr;
    VertexShader vertex{};
    ID3D10Buffer* constants[D3D10_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT]{};
    ID3D10Buffer* prior[3]{};
    ID3D10BlendState* motionBlend[16]{};
    std::unordered_map<uintptr_t, NativeProvider> providers;
    std::unordered_map<ID3D10RenderTargetView*, bool> targets;
    int eye = -1;
    uint32_t frame = 0;
    unsigned width = 0, height = 0;
    uint32_t previousFrame = NoPreviousFrame;
    bool replacing = false, saturated = false;
};
thread_local Renderer render;

uint64_t PaletteHash(const void* data) {
    // Only a lookup key. FindProvider still requires an exact full-palette comparison.
    const auto* bytes = static_cast<const uint8_t*>(data);
    uint64_t first, middle, last;
    memcpy(&first, bytes, sizeof(first));
    memcpy(&middle, bytes + PaletteBytes / 2, sizeof(middle));
    memcpy(&last, bytes + PaletteBytes - sizeof(last), sizeof(last));
    return first ^ (middle * 0x9e3779b97f4a7c15ull) ^ (last * 0x100000001b3ull);
}
void StoreProvider(NativeProvider& provider, const void* data) {
    provider.valid = data != nullptr;
    if (!data) return;
    memcpy(provider.pose.data(), data, PaletteBytes);
    provider.hash = PaletteHash(data);
}
SkinKey FindProvider(const ConstantUpload& palette) {
    if (render.saturated) return {};
    const auto hash = PaletteHash(palette.data.data());
    SkinKey key;
    for (const auto& entry : render.providers) {
        const auto& p = entry.second;
        if (!p.valid || p.hash != hash || memcmp(p.pose.data(), palette.data.data(), PaletteBytes)) continue;
        if (key.handle && !(key == p.key)) return {};
        key = p.key;
    }
    return key;
}
bool ConstantSize(unsigned bytes) {
    return bytes == PaletteBytes || bytes == CameraBytes || bytes == MaxWorldBytes || bytes == 304;
}
bool AssemblePose(const DrawKey& base, const VertexShader& shader, DrawKey& key, Pose& pose) {
    AcquireSRWLockShared(&lock);
    const auto world = uploads.find(render.constants[0]);
    const auto camera = uploads.find(render.constants[1]);
    const auto skin = uploads.find(render.constants[shader.layout.skinSlot]);
    const bool ready = world != uploads.end() && world->second.valid &&
        world->second.bytes == (shader.layout.worldColumn == 14 ? 512 : 304) &&
        camera != uploads.end() && camera->second.valid && camera->second.bytes == CameraBytes &&
        skin != uploads.end() && skin->second.valid && skin->second.bytes == PaletteBytes;
    if (ready) {
        key = base;
        key.skin = FindProvider(skin->second);
        if (key.skin.handle) {
            memcpy(pose.world.data(), world->second.data.data(), world->second.bytes);
            memcpy(pose.camera.data(), camera->second.data.data(), CameraBytes);
            memcpy(pose.skin.data(), skin->second.data.data(), PaletteBytes);
            pose.frame = render.frame;
        }
    }
    ReleaseSRWLockShared(&lock);
    return ready && key.skin.handle;
}
void ResetTexture(MotionTexture& target) {
    Release(target.rtv); Release(target.srv);
    target = {};
}
bool EnsureTexture(ID3D10Device* dev, MotionTexture& texture) {
    if (texture.width == render.width && texture.height == render.height) return texture.rtv != nullptr;
    ResetTexture(texture);
    texture.width = render.width; texture.height = render.height;
    D3D10_TEXTURE2D_DESC desc{};
    desc.Width = texture.width; desc.Height = texture.height;
    desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
    desc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
    desc.BindFlags = D3D10_BIND_SHADER_RESOURCE | D3D10_BIND_RENDER_TARGET;
    ID3D10Texture2D* resource = nullptr;
    if (FAILED(dev->CreateTexture2D(&desc, nullptr, &resource))) return false;
    const bool ok = SUCCEEDED(dev->CreateRenderTargetView(resource, nullptr, &texture.rtv)) &&
                    SUCCEEDED(dev->CreateShaderResourceView(resource, nullptr, &texture.srv));
    Release(resource);
    if (!ok) { Release(texture.rtv); Release(texture.srv); }
    return ok;
}
bool ColorTarget(ID3D10RenderTargetView* view) {
    const auto existing = render.targets.find(view);
    if (existing != render.targets.end()) return existing->second;
    D3D10_RENDER_TARGET_VIEW_DESC viewDesc{};
    view->GetDesc(&viewDesc);
    bool ok = false;
    if (viewDesc.ViewDimension == D3D10_RTV_DIMENSION_TEXTURE2D && viewDesc.Texture2D.MipSlice == 0 &&
        (viewDesc.Format == DXGI_FORMAT_R8G8B8A8_UNORM || viewDesc.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB ||
         viewDesc.Format == DXGI_FORMAT_R16G16B16A16_FLOAT || viewDesc.Format == DXGI_FORMAT_R11G11B10_FLOAT)) {
        ID3D10Resource* resource = nullptr;
        view->GetResource(&resource);
        if (resource) {
            D3D10_TEXTURE2D_DESC desc{};
            static_cast<ID3D10Texture2D*>(resource)->GetDesc(&desc);
            ok = desc.Width == render.width && desc.Height == render.height && desc.SampleDesc.Count == 1;
            Release(resource);
        }
    }
    render.targets.emplace(view, ok);
    return ok;
}
bool EnsureBuffers(ID3D10Device* dev) {
    const unsigned sizes[] = {MaxWorldBytes, CameraBytes, PaletteBytes};
    for (unsigned i = 0; i < 3; ++i) {
        if (render.prior[i]) continue;
        D3D10_BUFFER_DESC desc{};
        desc.ByteWidth = sizes[i];
        desc.BindFlags = D3D10_BIND_CONSTANT_BUFFER;
        if (FAILED(dev->CreateBuffer(&desc, nullptr, &render.prior[i]))) return false;
    }
    return true;
}
ID3D10PixelShader* PixelVariant(ID3D10Device* device, ID3D10PixelShader* shader) {
    AcquireSRWLockExclusive(&lock);
    const auto it = pixels.find(shader);
    if (it != pixels.end() && !it->second.code.empty()) {
        if (!pixelDonor) {
            HMODULE compiler = GetModuleHandleW(L"d3dcompiler_47.dll");
            if (!compiler) compiler = LoadLibraryW(L"d3dcompiler_47.dll");
            const auto compile = compiler ? reinterpret_cast<pD3DCompile>(GetProcAddress(compiler, "D3DCompile")) : nullptr;
            if (compile) compile(MotionPS, sizeof(MotionPS) - 1, "fc2vr_skin_motion", nullptr, nullptr,
                                 "main", "ps_4_0", 0, 0, &pixelDonor, nullptr);
        }
        if (pixelDonor) {
            const auto& code = it->second.code;
            const auto patched = Pixel(code.data(), code.size(), pixelDonor->GetBufferPointer(), pixelDonor->GetBufferSize());
            if (!patched.empty()) {
                // Creation is routed through the device hook. Internal shaders skip registration.
                render.replacing = true;
                device->CreatePixelShader(patched.data(), patched.size() * 4, &it->second.variant);
                render.replacing = false;
            }
        }
        pixelBytes -= it->second.code.size();
        Bytes{}.swap(it->second.code);
    }
    auto* variant = it == pixels.end() ? nullptr : it->second.variant;
    ReleaseSRWLockExclusive(&lock);
    return variant;
}
bool CloseWorld(const Pose& a, const Pose& b, unsigned col) {
    for (unsigned axis = 0; axis < 3; ++axis) {
        float one, two;
        const auto at = (col + axis) * 16 + 12;
        memcpy(&one, a.world.data() + at, 4);
        memcpy(&two, b.world.data() + at, 4);
        if (!std::isfinite(one) || !std::isfinite(two) || fabsf(one - two) > 4) return false;
    }
    return true;
}
bool ContinuousPose(const Pose& prior, const Pose& current, unsigned column) {
    return render.previousFrame != NoPreviousFrame && prior.frame == render.previousFrame &&
           !prior.ambiguous && CloseWorld(prior, current, column);
}
}

bool Enabled() { return enabled.load(std::memory_order_relaxed); }
bool InEye() { return Enabled() && render.eye >= 0; }
void Configure(bool useMotion) { enabled.store(useMotion, std::memory_order_relaxed); }

void RegisterVertex(ID3D10Device* dev, ID3D10VertexShader* shader, const void* data, size_t bytes) {
    if (!Enabled() || render.replacing || !shader || !data) return;
    const auto layout = Layout(data, bytes);
    ID3D10VertexShader* variant = nullptr;
    if (layout.skinSlot) {
        const auto patched = Vertex(data, bytes, layout);
        if (!patched.empty()) {
            render.replacing = true;
            dev->CreateVertexShader(patched.data(), patched.size() * 4, &variant);
            render.replacing = false;
        }
    }
    AcquireSRWLockExclusive(&lock);
    const auto old = vertices.find(shader);
    if (old != vertices.end()) { Release(old->second.variant); vertices.erase(old); }
    if (variant) vertices.emplace(shader, VertexShader{variant, layout});
    ReleaseSRWLockExclusive(&lock);
}
void RegisterPixel(ID3D10Device*, ID3D10PixelShader* shader, const void* data, size_t bytes) {
    if (!Enabled() || render.replacing || !shader || !data) return;
    AcquireSRWLockExclusive(&lock);
    const auto old = pixels.find(shader);
    if (old != pixels.end()) {
        pixelBytes -= old->second.code.size();
        Release(old->second.variant); pixels.erase(old);
    }
    if (bytes >= 32 && bytes < 65536 && bytes <= MaxPixelBytes - pixelBytes) {
        const auto* start = static_cast<const uint8_t*>(data);
        pixels.emplace(shader, PixelShader{nullptr, Bytes(start, start + bytes)});
        pixelBytes += bytes;
    }
    ReleaseSRWLockExclusive(&lock);
}
void BindVertex(ID3D10VertexShader* shader) {
    if (render.replacing || shader == render.vs) return;
    render.vs = shader;
    AcquireSRWLockShared(&lock);
    const auto entry = vertices.find(shader);
    render.vertex = entry == vertices.end() ? VertexShader{} : entry->second;
    ReleaseSRWLockShared(&lock);
}
void BindConstants(unsigned slot, unsigned count, ID3D10Buffer* const* buffers) {
    if (render.replacing) return;
    for (unsigned i = 0; i < count && slot + i < std::size(render.constants); ++i)
        render.constants[slot + i] = buffers ? buffers[i] : nullptr;
}
void RegisterBuffer(ID3D10Buffer* buffer, const D3D10_BUFFER_DESC& desc, const void* data) {
    if (!Enabled()) return;
    AcquireSRWLockExclusive(&lock);
    uploads.erase(buffer);
    if ((desc.BindFlags & D3D10_BIND_CONSTANT_BUFFER) && ConstantSize(desc.ByteWidth) && uploads.size() < 4096) {
        auto& result = uploads[buffer];
        result.bytes = desc.ByteWidth;
        result.valid = data != nullptr;
        if (data) memcpy(result.data.data(), data, result.bytes);
    }
    ReleaseSRWLockExclusive(&lock);
}
bool TracksBuffer(ID3D10Buffer* buffer) {
    if (!Enabled() || render.replacing) return false;
    AcquireSRWLockShared(&lock);
    const bool found = uploads.find(buffer) != uploads.end();
    ReleaseSRWLockShared(&lock);
    return found;
}
void Upload(ID3D10Buffer* buffer, const void* data) {
    if (!data || !Enabled() || render.replacing) return;
    AcquireSRWLockExclusive(&lock);
    const auto entry = uploads.find(buffer);
    if (entry != uploads.end()) {
        memcpy(entry->second.data.data(), data, entry->second.bytes);
        entry->second.valid = true;
    }
    ReleaseSRWLockExclusive(&lock);
}
void Provider(uintptr_t provider, uint64_t handle, uint64_t subset, const void* cleanPose) {
    if (!InEye() || !handle) return;
    if (render.providers.size() == MaxProviders && !render.providers.count(provider)) {
        render.saturated = true;
        return;
    }
    auto& entry = render.providers[provider];
    entry.key = {handle, subset};
    StoreProvider(entry, cleanPose);
}
void ProviderFilled(uintptr_t provider, const void* pose) {
    if (!InEye()) return;
    const auto entry = render.providers.find(provider);
    if (entry != render.providers.end()) StoreProvider(entry->second, pose);
}

void BeginEye(ID3D10Device* device, int eye, uint32_t frame, unsigned width, unsigned height, uint32_t previousFrame) {
    if (!Enabled() || !device || !width || !height) return;
    if (render.device != device) {
        for (auto& buffer : render.prior) Release(buffer);
        for (auto& state : render.motionBlend) Release(state);
        for (auto& entry : eyes) { ResetTexture(entry.texture); entry.poses.clear(); }
        render.device = device;
    }
    render.eye = eye; render.frame = frame; render.width = width; render.height = height;
    render.previousFrame = previousFrame; render.saturated = false;
    render.providers.clear(); render.targets.clear();
    auto& state = eyes[eye];
    state.texture.wrote = false;
    // Match the very image DLSS uses for this eye, including the alternating
    // cadence. A same-age pose from a different eye or actor is never eligible.
    for (auto it = state.poses.begin(); it != state.poses.end();) {
        if (previousFrame == NoPreviousFrame || it->second.frame != previousFrame) it = state.poses.erase(it);
        else ++it;
    }
}
void EndEye() {
    if (!InEye()) return;
    auto& eye = eyes[render.eye];
    eye.providers += unsigned(render.providers.size());
    if (render.frame % 120 == 0) {
        if (render.frame < 1000 || g_diagLog) LOG("dlss skin eye=%d frame=%u providers=%u indexed=%u candidates=%u associated=%u motion_draws=%u",
            render.eye, render.frame, eye.providers, eye.indexed, eye.draws, eye.matches, eye.writes);
        eye.providers = eye.indexed = eye.draws = eye.matches = eye.writes = 0;
    }
    render.eye = -1;
}
ID3D10ShaderResourceView* MotionView(int eye) {
    return Enabled() && eyes[eye].texture.wrote ? eyes[eye].texture.srv : nullptr;
}

bool WriteDraw(ID3D10Device* dev, UINT count, UINT first, INT baseVertex) {
    const auto shader = render.vertex;
    if (!InEye() || render.replacing || dev != render.device) return false;
    auto& eye = eyes[render.eye];
    ++eye.indexed;
    if (!shader.variant) return false;
    ++eye.draws;
    ID3D10RenderTargetView* targets[2]{};
    ID3D10DepthStencilView* depth = nullptr;
    dev->OMGetRenderTargets(2, targets, &depth);
    const bool targetOk = depth && targets[0] && !targets[1] && ColorTarget(targets[0]);
    if (!targetOk) {
        Release(targets[0]); Release(targets[1]); Release(depth);
        return false;
    }
    ID3D10Buffer* index = nullptr;
    DXGI_FORMAT indexFormat{};
    UINT indexOffset = 0;
    dev->IAGetIndexBuffer(&index, &indexFormat, &indexOffset);
    DrawKey key;
    Pose live;
    const bool havePose = index && AssemblePose({{}, reinterpret_cast<uintptr_t>(index), count, first,
                                       indexOffset, shader.layout.worldColumn, baseVertex}, shader, key, live);
    Release(index);
    if (!havePose || (eye.poses.size() == MaxPoses && !eye.poses.count(key))) {
        Release(targets[0]); Release(depth);
        return false;
    }
    ++eye.matches;
    auto& saved = eye.poses[key];
    if (saved.frame == render.frame) {
        if (saved.world != live.world || saved.camera != live.camera || saved.skin != live.skin) saved.ambiguous = true;
        Release(targets[0]); Release(depth);
        return false;
    }
    const Pose prior = saved;
    saved = std::move(live);
    const bool continuous = ContinuousPose(prior, saved, shader.layout.worldColumn);
    if (render.previousFrame == NoPreviousFrame) {
        Release(targets[0]); Release(depth);
        return false;
    }
    ID3D10PixelShader* originalPS = nullptr;
    ID3D10VertexShader* originalVS = nullptr;
    dev->PSGetShader(&originalPS);
    dev->VSGetShader(&originalVS);
    auto* pixel = originalPS && originalVS == render.vs ? PixelVariant(dev, originalPS) : nullptr;
    ID3D10BlendState* blend = nullptr;
    FLOAT factors[4]{};
    UINT sampleMask = 0;
    D3D10_BLEND_DESC desc{};
    if (pixel) dev->OMGetBlendState(&blend, factors, &sampleMask);
    if (blend) blend->GetDesc(&desc);
    const bool opaque = !blend || (!desc.AlphaToCoverageEnable && !desc.BlendEnable[0]);
    ID3D10BlendState* motionBlend = nullptr;
    const bool adjustMask = blend && (desc.BlendEnable[1] || desc.RenderTargetWriteMask[1] != 15);
    if (opaque && adjustMask) {
        auto& state = render.motionBlend[desc.RenderTargetWriteMask[0] & 15];
        if (!state) {
            desc.BlendEnable[1] = FALSE;
            desc.RenderTargetWriteMask[1] = 15;
            dev->CreateBlendState(&desc, &state);
        }
        motionBlend = state;
    }
    auto& motion = eye.texture;
    if (!pixel || !opaque || (adjustMask && !motionBlend) || !EnsureTexture(dev, motion) || !EnsureBuffers(dev)) {
        Release(blend); Release(originalPS); Release(originalVS);
        Release(targets[0]); Release(depth);
        return false;
    }
    ID3D10Buffer* originalConstants[3]{};
    dev->VSGetConstantBuffers(PriorWorldSlot, 3, originalConstants);
    render.replacing = true;
    if (!motion.wrote) {
        constexpr FLOAT empty[4]{};
        dev->ClearRenderTargetView(motion.rtv, empty);
    }
    // A zero previous projection gives MotionPS an explicit no-history marker on
    // the same alpha-tested pixels the game drew, including LOD or actor changes.
    static constexpr std::array<uint8_t, CameraBytes> noCamera{};
    const auto& guidePose = continuous ? prior : saved;
    dev->UpdateSubresource(render.prior[0], 0, nullptr, guidePose.world.data(), 0, 0);
    dev->UpdateSubresource(render.prior[1], 0, nullptr, continuous ? prior.camera.data() : noCamera.data(), 0, 0);
    dev->UpdateSubresource(render.prior[2], 0, nullptr, guidePose.skin.data(), 0, 0);
    targets[1] = motion.rtv;
    dev->OMSetRenderTargets(2, targets, depth);
    if (motionBlend) dev->OMSetBlendState(motionBlend, factors, sampleMask);
    dev->VSSetConstantBuffers(PriorWorldSlot, 3, render.prior);
    dev->VSSetShader(shader.variant);
    dev->PSSetShader(pixel);
    // The runtime chooses a new native draw variant for the changed state.
    dev->DrawIndexed(count, first, baseVertex);
    dev->PSSetShader(originalPS);
    dev->VSSetShader(originalVS);
    dev->VSSetConstantBuffers(PriorWorldSlot, 3, originalConstants);
    if (motionBlend) dev->OMSetBlendState(blend, factors, sampleMask);
    dev->OMSetRenderTargets(1, targets, depth);
    render.replacing = false;
    for (auto& buffer : originalConstants) Release(buffer);
    Release(blend); Release(originalPS); Release(originalVS); Release(targets[0]); Release(depth);
    motion.wrote = true;
    ++eye.writes;
    return true;
}

void Shutdown() {
    for (auto& eye : eyes) { ResetTexture(eye.texture); eye.poses.clear(); }
    for (auto& buffer : render.prior) Release(buffer);
    for (auto& state : render.motionBlend) Release(state);
    AcquireSRWLockExclusive(&lock);
    for (auto& entry : vertices) Release(entry.second.variant);
    for (auto& entry : pixels) Release(entry.second.variant);
    vertices.clear(); pixels.clear(); uploads.clear();
    Release(pixelDonor);
    pixelBytes = 0;
    ReleaseSRWLockExclusive(&lock);
}
}
