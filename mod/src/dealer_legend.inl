// Included by main.cpp after the native Oasis lookup and before frame submission.
#include "dealer_legend_draw.h"

static void DealerLegendTick(bool menu,bool loading) {
    using namespace fc2vr::dealer;
    static_assert(LegendWidth==xr::MenuW && LegendMaxHeight<=xr::MenuH);
    if (!menu || loading || !controls::MenuControls() || !controls::Active() || !xr::InputCurrent()) return;
    const auto page=notebook::DealerPage();
    static void* previousManager=nullptr;
    static const Legend* copy=nullptr;
    static Page drawn=Page::None;
    if (page==Page::None) {previousManager=nullptr;drawn=Page::None;return;}
    if (!o_TutorialLookup) return;
    const auto address=gameaddr::LocalAddress(g_base,0x11593b68);
    void* manager=address?*reinterpret_cast<void**>(address):nullptr;
    if (!manager) return;
    if (manager!=previousManager) {
        const auto* probe=o_TutorialLookup(manager,nullptr,vr_help::Section,vr_help::Crc("TU10_HEADER"),0x079c5159);
        if (!probe || !*probe) return;
        copy=LegendFor(probe);previousManager=manager;drawn=Page::None;
    }
    if (!copy) return;
    static LegendPixels pixels{};
    static uint32_t revision=0;
    static int rows=0;
    if (page!=drawn) {
        rows=DrawLegend(*copy,page,pixels);
        drawn=page;
        if (++revision==0) ++revision;
    }
    if (rows) xr::SetMenuFooter(pixels,rows,revision);
}
