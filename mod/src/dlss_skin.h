#pragma once

#include <d3d10.h>
#include <cstdint>

namespace dlss_skin {
bool Enabled();
bool InEye();
void Configure(bool enabled);
void RegisterVertex(ID3D10Device*, ID3D10VertexShader*, const void*, size_t);
void RegisterPixel(ID3D10Device*, ID3D10PixelShader*, const void*, size_t);
void BindVertex(ID3D10VertexShader*);
void BindConstants(unsigned slot, unsigned count, ID3D10Buffer* const*);
void RegisterBuffer(ID3D10Buffer*, const D3D10_BUFFER_DESC&, const void*);
bool TracksBuffer(ID3D10Buffer*);
void Upload(ID3D10Buffer*, const void*);
void Provider(uintptr_t provider, uint64_t handle, uint64_t subset, const void* cleanPose);
void ProviderFilled(uintptr_t provider, const void* pose);
constexpr uint32_t NoPreviousFrame = UINT32_MAX;
inline bool PreviousEyeFrame(uint32_t frame, uint32_t previous, bool alternating) {
    const uint32_t age = frame - previous;
    return previous != NoPreviousFrame && age > 0 && age <= (alternating ? 2u : 1u);
}
void BeginEye(ID3D10Device*, int eye, uint32_t frame, unsigned width, unsigned height, uint32_t previousFrame);
void EndEye();
ID3D10ShaderResourceView* MotionView(int eye);
void Shutdown();

bool WriteDraw(ID3D10Device*, UINT count, UINT first, INT baseVertex);
}
