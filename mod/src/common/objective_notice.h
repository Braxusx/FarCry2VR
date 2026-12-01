#pragma once
#include "dunia_name.h"
#include "hud_notice_layout.h"
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string_view>

namespace fc2vr::hud_notice {

inline constexpr std::uint32_t ObjectiveElement = dunia::Crc("a_new_objective");
inline constexpr std::uint32_t ObjectiveKey = 0x8cf36bc3;
inline constexpr std::uint32_t ObjectiveText = 0x81fdceb5;
inline constexpr std::size_t ObjectiveHudOffset = 0x168;
inline constexpr Geometry ObjectiveGeometry{16, 42, 2.25f, 2.25f};

// The longest retail title is 20 UTF-16 units. A larger custom title can
// keep the native layout if it would not fit the enlarged notice.
inline constexpr std::size_t MaxObjectiveTitle = 32;
inline constexpr std::size_t InlineTitleCapacity = 7;

inline bool ValidObjectiveTitleStorage(std::uint32_t length, std::uint32_t capacity) {
    return length > 0 && length <= MaxObjectiveTitle && capacity >= InlineTitleCapacity
        && length <= capacity;
}

// Magma keeps a UTF-16 string in the text widget at +0x1c. The engine can
// overwrite the same buffer as a notice starts, without changing its address.
template<class Readable>
inline std::wstring_view ReadObjectiveTitle(const std::uint8_t* widget, Readable readable) {
    if(!widget || !readable(widget,0x34)) return {};
    std::uint32_t length,capacity;
    std::memcpy(&length,widget+0x2c,sizeof length);
    std::memcpy(&capacity,widget+0x30,sizeof capacity);
    if(!ValidObjectiveTitleStorage(length,capacity)) return {};
    auto* text=reinterpret_cast<const wchar_t*>(widget+0x1c);
    if(capacity>InlineTitleCapacity) std::memcpy(&text,widget+0x1c,sizeof text);
    if(!text || !readable(text,(length+1)*sizeof(wchar_t)) || text[length]!=L'\0') return {};
    return {text,length};
}

inline bool IsObjectiveTitle(std::wstring_view displayed, std::wstring_view localized) {
    return !displayed.empty() && displayed.size() <= MaxObjectiveTitle && displayed != L" "
        && displayed == localized;
}

} // namespace fc2vr::hud_notice
