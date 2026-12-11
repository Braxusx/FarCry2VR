#pragma once

#include <openxr/openxr.h>
#include <algorithm>
#include <cstdint>

namespace fc2vr::presentation {
// The retail options pages share the same three button positions in the
// notebook panel. Draw only the selected button's outline in panel UVs.
inline void DrawOptionsHighlight(std::uint32_t* pixels,int width,int height,unsigned selected) {
    std::fill_n(pixels,width*height,0u);
    if (selected<1 || selected>3) return;
    const int center=int(width*(.233f+.1865f*float(selected-1)));
    const int halfWidth=int(width*.083f);
    const int top=int(height*.922f), bottom=int(height*.967f);
    constexpr std::uint32_t amber=0xff58c8ff; // RGBA texture, little endian
    for (int y=top;y<bottom;++y) {
        for (int x=center-halfWidth;x<=center+halfWidth;++x) {
            if (y<top+2 || y>=bottom-2 || x<center-halfWidth+2 || x>center+halfWidth-2)
                pixels[y*width+x]=amber;
        }
    }
}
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
