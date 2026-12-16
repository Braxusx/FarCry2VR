#if defined(FC2VR_TREE_FOG_TEST)
#include "tree_fog_shader.h"

namespace tree_fog_test {
static constexpr GUID AlternateShader = {0x709bfcd6,0x678d,0x40ce,{0x99,0xa0,0x9f,0xc4,0x50,0x75,0x3a,0xb0}};
static ID3D10Device* bufferDevice = nullptr;
static ID3D10Buffer* playerBuffer = nullptr;
static uint32_t sampledFrame = 0;
static bool sampled = false, validPosition = false;
static thread_local bool inDraw = false;
static bool bypassShadows = false;
static unsigned shadowEyes[2]{};

static bool TrunkCandidate(const void* code, size_t size) {
    if (!code || size < 32 || size > 262144) return false;
    const auto* bytes = static_cast<const char*>(code);
    constexpr char trunk[] = "RealtreeTrunk";
    return std::search(bytes, bytes + size, std::begin(trunk), std::end(trunk)) != bytes + size;
}

template<class Shader, class Create>
static void Register(ID3D10Device* device, Shader* stock, const dlss_skin_shader::Words& revised,
                     Create create, const char* pass, volatile LONG& count) {
    if (revised.empty()) return;
    Shader* alternate = nullptr;
    if (SUCCEEDED(create(device, revised.data(), revised.size() * 4, &alternate)) && alternate) {
        if (SUCCEEDED(stock->SetPrivateDataInterface(AlternateShader, alternate))) {
            const auto n = InterlockedIncrement(&count);
            if (n <= 3) LOG("tree pass test: registered %s trunk shader %ld", pass, n);
        }
        alternate->Release();
    }
}

template<class Create>
static void RegisterVertex(ID3D10Device* device, ID3D10VertexShader* stock, const void* code, size_t size, Create create) {
    if (!TrunkCandidate(code, size)) return;
    static volatile LONG count = 0;
    Register(device, stock, tree_fog_shader::PlayerDistance(code, size), create, "player-distance", count);
}

template<class Create>
static void RegisterPixel(ID3D10Device* device, ID3D10PixelShader* stock, const void* code, size_t size, Create create) {
    if (!TrunkCandidate(code, size)) return;
    static volatile LONG count = 0;
    Register(device, stock, tree_fog_shader::Unshadowed(code, size), create, "sun-shadow bypass", count);
}

static bool UpdatePlayer(ID3D10Device* device) {
    if (device != bufferDevice) {
        if (playerBuffer) playerBuffer->Release();
        playerBuffer = nullptr;
        bufferDevice = device;
        sampled = false;
    }
    if (sampled && sampledFrame == g_frame) return validPosition;
    sampled = true;
    sampledFrame = g_frame;
    float player[4]{}, heading;
    validPosition = arms::PlayerState(player, &heading);
    if (!validPosition) return false;
    if (!playerBuffer) {
        D3D10_BUFFER_DESC desc{};
        desc.ByteWidth = sizeof player;
        desc.Usage = D3D10_USAGE_DEFAULT;
        desc.BindFlags = D3D10_BIND_CONSTANT_BUFFER;
        const D3D10_SUBRESOURCE_DATA initial{player, 0, 0};
        validPosition = SUCCEEDED(device->CreateBuffer(&desc, &initial, &playerBuffer));
    } else {
        device->UpdateSubresource(playerBuffer, 0, nullptr, player, 0, 0);
    }
    return validPosition;
}

template<class Shader>
static Shader* Alternate(Shader* stock) {
    if (!stock) return nullptr;
    Shader* alternate = nullptr;
    UINT size = sizeof alternate;
    if (FAILED(stock->GetPrivateData(AlternateShader, &size, &alternate))) return nullptr;
    return alternate;
}

static bool ToggleShadows() {
    bypassShadows = !bypassShadows;
    shadowEyes[bypassShadows] = 0;
    LOG("tree pass test: trunk sun shadows %s", bypassShadows ? "bypassed" : "stock");
    return bypassShadows;
}

// Read actual draw state so renderer state-block restores cannot leave the
// test using a stale cached shader binding.
class Draw {
    ID3D10Device* device = nullptr;
    ID3D10VertexShader* vertex = nullptr;
    ID3D10PixelShader* pixel = nullptr;
    ID3D10Buffer* previous = nullptr;
    bool changedVertex = false, changedPixel = false;
public:
    explicit Draw(ID3D10Device* d) {
        if (inDraw || !g_inEye || g_renderEye < 0 || g_renderEye > 1 || freecam::Active()) return;
        device = d;
        inDraw = true;
        const unsigned bit = 1u << g_renderEye;
        d->VSGetShader(&vertex);
        if (auto* alternate = Alternate(vertex)) {
            if (UpdatePlayer(d)) {
                d->VSGetConstantBuffers(tree_fog_shader::PlayerSlot, 1, &previous);
                d->VSSetConstantBuffers(tree_fog_shader::PlayerSlot, 1, &playerBuffer);
                d->VSSetShader(alternate);
                changedVertex = true;
                static unsigned eyes = 0;
                if (!(eyes & bit)) {
                    eyes |= bit;
                    LOG("tree fog test: player-distance trunk draw active for eye %d", g_renderEye);
                }
            }
            alternate->Release();
        }

        d->PSGetShader(&pixel);
        if (auto* alternate = Alternate(pixel)) {
            if (bypassShadows) {
                d->PSSetShader(alternate);
                changedPixel = true;
            }
            auto& eyes = shadowEyes[bypassShadows];
            if (!(eyes & bit)) {
                eyes |= bit;
                LOG("tree pass test: trunk sun shadow %s draw active for eye %d",
                    bypassShadows ? "bypass" : "stock", g_renderEye);
            }
            alternate->Release();
        }
    }
    ~Draw() {
        if (changedPixel) device->PSSetShader(pixel);
        if (changedVertex) {
            device->VSSetShader(vertex);
            device->VSSetConstantBuffers(tree_fog_shader::PlayerSlot, 1, &previous);
        }
        if (previous) previous->Release();
        if (pixel) pixel->Release();
        if (vertex) vertex->Release();
        if (device) inDraw = false;
    }
    Draw(const Draw&) = delete;
    Draw& operator=(const Draw&) = delete;
};
}
#define FC2VR_TREE_FOG_DRAW(device) tree_fog_test::Draw treeFogDraw(device)
#else
#define FC2VR_TREE_FOG_DRAW(device) ((void)0)
#endif
