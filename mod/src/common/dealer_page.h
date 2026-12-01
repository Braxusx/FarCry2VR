#pragma once

#include "notebook_capture.h"
#include <array>
#include <cstddef>
#include <cstdint>

namespace fc2vr::dealer {
enum class Page { None, Shop, Checkout };

// Dunia submits Magma pages in layer order. A stock message box can remain
// above the open dealer, including the advertisement on first entry.
template<class Reader>
Page ReadPage(std::uint32_t engineSlot, Reader read) {
    constexpr std::uint32_t dealerId = 0xca8d256b;
    constexpr std::uint32_t shopId = 0x8d8d67c6;
    constexpr std::uint32_t checkoutId = 0x7232916e;

    const auto page=notebook::capture::TopMagmaPage(engineSlot,read);
    std::array<std::uint32_t,0x64/4> header{};
    if (!page || page>UINT32_MAX-sizeof header || !read(page,header.data(),sizeof header)
        || header[8/4]!=dealerId || !(header[0x60/4]&0xff)) return Page::None;
    const auto first=header[0x28/4], end=header[0x2c/4];
    // Both authored layouts begin with the Shop and Checkout PageInstances.
    std::array<std::uint32_t,2> children{};
    if (!first || end<first || end-first<sizeof children || !read(first,children.data(),sizeof children)) return Page::None;
    bool visible[2]{};
    for (std::size_t i=0;i<children.size();++i) {
        std::array<std::uint32_t,0x38/4> element{};
        if (!children[i] || children[i]>UINT32_MAX-sizeof element || !read(children[i],element.data(),sizeof element)
            || element[4/4]!=page || element[8/4]!=(i==0 ? shopId : checkoutId)) return Page::None;
        // CBazaarComputerUI switches these bits oppositely, then moves focus.
        visible[i]=(element[0x34/4]&1)!=0;
    }
    if (visible[0]==visible[1] || notebook::capture::TopMagmaPage(engineSlot,read)!=page) return Page::None;
    return visible[0] ? Page::Shop : Page::Checkout;
}
}
