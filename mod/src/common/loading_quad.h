#pragma once
#include <openxr/openxr.h>
#include "panel_anchor.h"

namespace fc2vr::presentation {
// Shared by the compositor adapter and its offline descriptor test. The
// loading image is opaque and fixed in LOCAL space, with its native UI aspect.
inline void ConfigureLoadingQuad(XrCompositionLayerQuad& quad,XrSpace local,XrSwapchain image,
                                 int widthPixels,int heightPixels,const XrPosef& pose,
                                 float widthMetres,float contentAspect) {
    quad={};quad.type=XR_TYPE_COMPOSITION_LAYER_QUAD;
    quad.space=local;quad.eyeVisibility=XR_EYE_VISIBILITY_BOTH;
    quad.subImage.swapchain=image;quad.subImage.imageRect.extent={widthPixels,heightPixels};
    quad.pose=pose;
    quad.size={widthMetres,tracking::PanelHeight(widthMetres,contentAspect,float(widthPixels)/heightPixels)};
}
}
