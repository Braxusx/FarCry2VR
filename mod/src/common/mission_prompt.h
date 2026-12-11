#pragma once

#include "notebook_capture.h"
#include <array>

namespace notebook::capture {

constexpr std::uint32_t kMessageManagerVa = 0x10f2e43c;
constexpr std::uint32_t kConfirmationVtableVa = 0x10e19734;

// Scripted Yes/No questions and loading both use the native showconsole
// action map. The MESSAGEBOX layout is also shared with other menus.
template<class Reader>
std::uint32_t TopMessagePage(std::uint32_t managerSlot, std::uint32_t requiredVtable,
                        std::uint32_t engineSlot, Reader read) {
    if (!managerSlot || !engineSlot) return false;
    const auto frontPage = [&]() -> std::uint32_t {
        std::uint32_t manager{}, queue[2]{}, record{}, page{};
        // The native message manager sorts pending records before displaying
        // the first. Other queue entries can remain alive behind that dialog.
        if (!read(managerSlot, &manager, sizeof manager) || !manager || manager > UINT32_MAX-0x38
            || !read(manager+0x30, queue, sizeof queue) || !queue[0] || !queue[1]
            || !read(queue[0], &record, sizeof record) || !record
            || !read(record, &page, sizeof page)) return 0;
        return page;
    };
    const auto page = frontPage();
    std::array<std::uint32_t,0x70/4> owner{};
    if (!page || page > UINT32_MAX-sizeof owner || !read(page,owner.data(),sizeof owner)
        || (requiredVtable && owner[0] != requiredVtable) || owner[0x6c/4] != 0) return false;

    // CUIPageBase::Display submits its +0x14 Magma page, then sets state 0.
    // Checking both stacks also excludes a different overlay above the prompt.
    const auto widget = owner[0x14/4];
    std::array<std::uint32_t,0x64/4> magma{};
    if (!widget || widget > UINT32_MAX-sizeof magma || TopMagmaPage(engineSlot,read) != widget
        || !read(widget,magma.data(),sizeof magma) || magma[8/4] != 0x4b4b4911
        || !(magma[0x60/4] & 0xff)) return false;
    return frontPage() == page && read(page,owner.data(),sizeof owner) && (!requiredVtable || owner[0] == requiredVtable)
        && owner[0x14/4] == widget && owner[0x6c/4] == 0 && TopMagmaPage(engineSlot,read) == widget ? page : 0;
}

template<class Reader>
bool MissionPromptActive(std::uint32_t managerSlot, std::uint32_t confirmationVtable,
                         std::uint32_t engineSlot, Reader read) {
    return confirmationVtable && TopMessagePage(managerSlot,confirmationVtable,engineSlot,read);
}

} // namespace notebook::capture
