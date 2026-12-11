#pragma once
#include <d3d10.h>
#include <cstddef>
#include <cstdint>

// Render-thread only. Caller owns native scene passes, lens poses and assets.
// No pointers into game objects are retained or dereferenced here.
namespace physical_scope_draw {
struct Token {std::uint64_t frame=0;std::uintptr_t weapon=0;std::uint32_t profile=0;};
struct ReticleVertex {float position[2],uv[2],color[4];};
struct ReticleRun {
    const ReticleVertex* vertices=nullptr;
    unsigned count=0;
    bool alphaTest=false; // cutout is opaque after threshold, matching stock black bars
};
struct ReticleView {
    // Immutable content key; change it whenever geometry/texture changes.
    std::uint64_t key=0;
    ReticleRun runs[4]{};
    unsigned runCount=0;
    const std::uint8_t* rgba=nullptr;
    unsigned width=0,height=0;
};
struct DrawParams {
    Token token{};
    float viewProjection[16]{}; // row-vector world * row-major matrix
    float eye[3]{},forward[3]{};
    float center[3]{},right[3]{},up[3]{},axis[3]{}; // axis points toward target
    // Ordered convex rear-lens boundary, offsets along unit right/up, game units.
    float aperture[32][2]{};
    unsigned apertureCount=0;
    float halfSize[2]{}; // aperture half extents in game units
    // imageTan = halfSize / eye axial distance / magnification.
    // sourceTan is the captured scene's actual frustum; reticleTan is authored.
    float sourceTan[2]{},imageTan[2]{},reticleTan[2]{};
    float linearDepthScale=1;
    float depthBias=.00075f; // bounded to 0..2mm in current game units
    float exitPupilRadius=.018f,clearPupilRadius=.012f;
    float minRelief=.025f,clearRelief=.6f,maxRelief=1.f;
    float visibility=1;
    ReticleView reticle{};
};
using DrawCall=void(STDMETHODCALLTYPE*)(ID3D10Device*,UINT,UINT);
bool Init(ID3D10Device*);
bool StoreScene(ID3D10Device*,ID3D10Texture2D*,Token);
// Requires a captured scene with exactly matching frame, weapon and profile.
// Linear depth is the game's positive eye-forward depth, scaled as specified.
// The caller may pass its original Draw function to avoid existing draw hooks.
bool Draw(ID3D10Device*,ID3D10Texture2D* target,ID3D10Texture2D* linearDepth,
          const DrawParams&,DrawCall=nullptr);
void InvalidateScene();
void Release();
}
