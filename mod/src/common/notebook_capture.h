#pragma once

#include <cstddef>
#include <cstdint>

namespace notebook::capture {

// Dunia orders its submitted Magma pages by layer. An unrelated modal owns
// input while it is on top of an otherwise visible menu.
template<class Reader>
uint32_t TopMagmaPage(uint32_t engineSlot, Reader read) {
    uint32_t engine = 0, rows[2]{};
    if (!engineSlot || !read(engineSlot,&engine,sizeof engine) || !engine || engine>UINT32_MAX-0x10
        || !read(engine+8,rows,sizeof rows)) return 0;
    const auto first=rows[0], end=rows[1];
    // Each row contains a native page pointer and its layer/input flags.
    if (!first || end<=first || (end-first)%8 || (end-first)/8>64) return 0;
    uint32_t page=0;
    return read(end-8,&page,sizeof page) ? page : 0;
}

// Read-only GOG CGameMenu/CMenuPage observation. Input action maps are not a
// visibility signal: the title notebook uses the loading action map. Register
// only menus observed by OptionsSetup, and remove them BEFORE native cleanup.
// The caller serializes registration, cleanup and reads. No game object is
// retained by ownership and no native state is written.
struct Menus {
    uint32_t owners[8]{};

    bool Add(uint32_t owner) {
        if (!owner) return false;
        for (auto value : owners) if (value == owner) return true;
        for (auto& value : owners) if (!value) { value = owner; return true; }
        return false; // Bounded, fail closed if an unexpected number coexist.
    }
    void Remove(uint32_t owner) {
        for (auto& value : owners) if (value == owner) value = 0;
    }

    template <class Reader> uint32_t VisibleOwner(Reader read) const {
        for (auto owner : owners) {
            if (!owner || owner > UINT32_MAX - 0x44) continue;
            // +34 input context, +38 root, +3c queued, +40 current page.
            uint32_t menu[4]{};
            if (!read(owner + 0x34, menu, sizeof menu)) continue;
            const uint32_t page = menu[3];
            if (!menu[0] || !page || page > UINT32_MAX - 0x144) continue;
            uint32_t words[0x144 / 4]{};
            if (!read(page, words, sizeof words)) continue;
            // SwitchPage/Show attach +20; Hide detaches it. Native page state
            // is 0 active, 1 closing, 2 closed. +140 must point back to owner.
            if (words[0x20 / 4] != menu[0] || words[0x6c / 4] > 1 ||
                words[0x140 / 4] != owner) continue;
            // Reject a page switch that occurred while taking the snapshot.
            uint32_t confirm[4]{};
            if (read(owner + 0x34, confirm, sizeof confirm) &&
                confirm[0] == menu[0] && confirm[3] == page) return owner;
        }
        return 0;
    }
};

} // namespace notebook::capture
