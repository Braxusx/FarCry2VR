#pragma once
#include <cstdint>

namespace fc2vr::presentation {
// Loading sometimes begins to draw a 3D viewport before its artwork is gone.
// Keep artwork evidence only for the current presented frame: a timer would
// hide live gameplay after the native loading controls have already released.
class LoadingPresentation {
    bool artwork=false, previousArtwork=false, sceneSampled=false;
public:
    // True requests clearing the already-copied scene before the first picture.
    bool ObserveTexture(std::uint32_t width,std::uint32_t height,std::uint32_t format) {
        // Native loading-picture alpha mask, also used by the existing HUD
        // placement policy. DXGI_FORMAT_A8_UNORM is 65.
        if(width==1280 && height==800 && format==65) {
            artwork=true;const bool clear=sceneSampled;sceneSampled=false;return clear;
        }
        return false;
    }
    bool Active(bool nativeLoadingControls) const { return nativeLoadingControls || artwork; }
    // The scene composite precedes the picture draw. Previous-frame artwork is
    // useful only to filter that draw; it must never prolong the loading panel.
    bool FilterScene(bool nativeLoadingControls) const { return nativeLoadingControls || artwork || previousArtwork; }
    void BeginUiPass() { sceneSampled=false; }
    bool SkipSceneDraw(bool nativeLoadingControls) {
        if(FilterScene(nativeLoadingControls)) return true;
        sceneSampled=true;return false;
    }
    void Presented() { previousArtwork=artwork; artwork=false; }
};
// Loading UI can sample the native scene through a second composite caller,
// not just the caller excluded by the normal HUD path. Native artwork is an
// A8 mask/compressed asset; the scene is an eye-sized RGBA render target.
inline bool LoadingSceneTexture(std::uint32_t width,std::uint32_t height,std::uint32_t format,
                                std::uint32_t bindings,std::uint32_t vertices,
                                std::uint32_t eyeWidth,std::uint32_t eyeHeight) {
    return eyeWidth>0 && eyeHeight>0 && width==eyeWidth && height==eyeHeight
        && format>=27 && format<=29 && (bindings&0x28)==0x28 && vertices==6;
}
}
