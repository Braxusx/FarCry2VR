// Native graphics/objects/mapcompass/gps_screen_d.xbt contains both
// the dark and cyan borders. The live map and symbols are separate draws.
namespace gps_screen {
// FNV-1a over each BC3 mip, excluding row padding. Lower quality settings
// can start the texture partway down this chain.
static constexpr uint32_t hashes[] = {
    0x8bf04b6d, 0xd94526ba, 0x7a60cdb3, 0x760dad36, 0x7874d1e3,
    0x7428a5d8, 0xf07d3cdd, 0x896a616a, 0x463ef92b
};
alignas(16) static const BYTE clearBlocks[256 * 128] = {}; // BC3 transparent black

static UINT Pitch(UINT width) { return ((width + 3) / 4) * 16; }
static bool Match(const D3D10_TEXTURE2D_DESC& t, UINT sub, const void* data, UINT pitch) {
    if (!data || t.ArraySize != 1 || t.SampleDesc.Count != 1 ||
        t.Width > 256 || t.Width < 8 || t.Height * 2 != t.Width ||
        (t.Width & (t.Width - 1)) || sub >= 9 ||
        (t.Format != DXGI_FORMAT_BC3_UNORM && t.Format != DXGI_FORMAT_BC3_UNORM_SRGB &&
         t.Format != DXGI_FORMAT_BC3_TYPELESS)) return false;
    UINT level = sub;
    for (UINT w = t.Width; w < 256; w *= 2) ++level;
    if (level >= 9) return false;
    // Even the last 1x1 mip occupies a complete 4x4 BC3 block.
    const UINT bytes = Pitch(256u >> level), rows = level < 5 ? (32u >> level) : 1u;
    if (pitch < bytes) return false;
    uint32_t h = 2166136261u;
    for (UINT y = 0; y < rows; ++y) {
        const auto* row = static_cast<const BYTE*>(data) + y * pitch;
        for (UINT x = 0; x < bytes; ++x) h = (h ^ row[x]) * 16777619u;
    }
    return h == hashes[level];
}

static void Report(UINT width, const char* path) {
    static LONG logged = 0;
    if (!InterlockedExchange(&logged, 1))
        LogWrite("GPS screen: cleared native gps_screen_d cyan and shadow overlay (%u wide, %s)", width, path);
}
} // namespace gps_screen
