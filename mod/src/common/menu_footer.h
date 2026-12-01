#pragma once

#include <openxr/openxr.h>

namespace fc2vr::presentation {
// Copy the native menu's plane and reference space. The gap is measured
// below its lower edge so the guide cannot cover native buttons or details.
inline void PlaceMenuFooter(XrCompositionLayerQuad& footer,const XrCompositionLayerQuad& menu,
                            int textureWidth,int rows) {
    footer.space=menu.space;
    footer.pose=menu.pose;
    footer.subImage.imageRect.extent={textureWidth,rows};
    footer.size.width=menu.size.width*.92f;
    footer.size.height=footer.size.width*float(rows)/textureWidth;
    const float down=(menu.size.height+footer.size.height)*.5f+menu.size.width*.013f;
    const auto& q=menu.pose.orientation;
    footer.pose.position.x-=down*2*(q.x*q.y-q.w*q.z);
    footer.pose.position.y-=down*(1-2*(q.x*q.x+q.z*q.z));
    footer.pose.position.z-=down*2*(q.y*q.z+q.w*q.x);
}
}
