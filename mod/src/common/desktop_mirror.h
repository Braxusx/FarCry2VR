#pragma once
#include <d3d10.h>

namespace desktop_mirror {

// Leave desktop recovery available when VR is disabled or its session stops.
inline bool Hidden(bool mirrorEnabled, int vrMode, bool ready, bool running) {
    return !mirrorEnabled && vrMode == 1 && ready && running;
}

// Call only AFTER all headset/menu/scope consumers have copied the backbuffer.
// ClearRenderTargetView does not change the engine's bound render state. Do not
// cache either the texture or its view: that would prevent native ResizeBuffers.
inline HRESULT Clear(ID3D10Device* device, ID3D10Texture2D* backbuffer) {
    if (!device || !backbuffer) return E_INVALIDARG;
    ID3D10RenderTargetView* view = nullptr;
    const HRESULT hr = device->CreateRenderTargetView(backbuffer, nullptr, &view);
    if (FAILED(hr)) return hr;
    const float black[4] = {0, 0, 0, 1};
    device->ClearRenderTargetView(view, black);
    view->Release();
    return S_OK;
}

} // namespace desktop_mirror
