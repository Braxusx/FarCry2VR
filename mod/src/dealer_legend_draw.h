#pragma once

#include "common/dealer_legend.h"
#include <windows.h>
#include <cstdint>

// Produce just the used rows of the existing OpenXR menu texture. The shop
// stays visible while the player reads the guide directly beneath it.
namespace fc2vr::dealer {

inline constexpr int LegendWidth=512;
inline constexpr int LegendLineHeight=26;
inline constexpr int LegendMaxHeight=2*LegendLineHeight+10;
using LegendPixels=std::uint32_t[LegendWidth*LegendMaxHeight];

inline int DrawLegend(const Legend& copy,Page page,LegendPixels& pixels) {
    if (page==Page::None) return 0;
    const wchar_t* lines[]={page==Page::Shop?copy.navigation:copy.buy,copy.checkout};
    const int count=page==Page::Shop?2:1;
    const int height=count*LegendLineHeight+10;
    HDC dc=CreateCompatibleDC(nullptr);
    if (!dc) return 0;
    BITMAPINFO info{};
    info.bmiHeader.biSize=sizeof info.bmiHeader;
    info.bmiHeader.biWidth=LegendWidth;
    info.bmiHeader.biHeight=-height;
    info.bmiHeader.biPlanes=1;
    info.bmiHeader.biBitCount=32;
    std::uint32_t* bits=nullptr;
    HBITMAP bitmap=CreateDIBSection(dc,&info,DIB_RGB_COLORS,reinterpret_cast<void**>(&bits),nullptr,0);
    HGDIOBJ previousBitmap=bitmap?SelectObject(dc,bitmap):nullptr;
    if (!bits || !previousBitmap || previousBitmap==HGDI_ERROR) {
        if (bitmap) DeleteObject(bitmap);
        DeleteDC(dc);
        return 0;
    }
    RECT bounds{0,0,LegendWidth,height};
    constexpr COLORREF background=RGB(19,26,22);
    SetDCBrushColor(dc,background);
    FillRect(dc,&bounds,static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    SetTextColor(dc,RGB(249,248,221));
    SetBkMode(dc,TRANSPARENT);
    HFONT font=nullptr;
    HGDIOBJ previousFont=nullptr;
    const bool japanese=*copy.nativePickup==L'\u62fe';
    const wchar_t* family=japanese?L"MS UI Gothic":L"Segoe UI";
    for (int size=23;size>=13;--size) {
        HFONT candidate=CreateFontW(-size,0,0,0,FW_SEMIBOLD,FALSE,FALSE,FALSE,japanese?SHIFTJIS_CHARSET:DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,ANTIALIASED_QUALITY,DEFAULT_PITCH,family);
        if (!candidate) break;
        auto original=SelectObject(dc,candidate);
        if (!original || original==HGDI_ERROR) {DeleteObject(candidate);break;}
        bool fits=true;
        for (int i=0;i<count;++i) {
            SIZE measure{};
            if (!GetTextExtentPoint32W(dc,lines[i],static_cast<int>(std::wcslen(lines[i])),&measure)
                || measure.cx>LegendWidth-20) fits=false;
        }
        if (fits) {font=candidate;previousFont=original;break;}
        SelectObject(dc,original);
        DeleteObject(candidate);
    }
    if (font) {
        for (int i=0;i<count;++i) {
            RECT row{10,5+i*LegendLineHeight,LegendWidth-10,5+(i+1)*LegendLineHeight};
            DrawTextW(dc,lines[i],-1,&row,DT_CENTER|DT_VCENTER|DT_SINGLELINE|DT_NOPREFIX);
        }
        GdiFlush();
        for (int i=0;i<LegendWidth*height;++i) {
            const auto bgr=bits[i];
            pixels[i]=0xff000000u|((bgr&255)<<16)|(bgr&0xff00)|((bgr>>16)&255);
        }
        SelectObject(dc,previousFont);
        DeleteObject(font);
    }
    SelectObject(dc,previousBitmap);
    DeleteObject(bitmap);
    DeleteDC(dc);
    return font?height:0;
}

} // namespace fc2vr::dealer
