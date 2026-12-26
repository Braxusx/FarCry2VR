#pragma once

#include <cstddef>
#include <cstdint>
#include "common/dealer_page.h"
#include "common/play_setup.h"
#include "common/weapon_alignment.h"

namespace notebook {
int GuidePage();
void GuideStep(int direction);

struct Callbacks {
    Values (*read)();
    // Called on the native menu thread by Apply changes. Edits remain staged
    // until then. False keeps the staged values and shows a retryable error.
    bool (*apply)(Page,const Values&);
    // Hide controls which have no effect in the current rendering mode or
    // whose required native hook did not install. They never silently apply.
    bool (*available)(Id);
    bool (*readAlignment)(fc2vr::alignment::Weapon&);
    bool (*saveAlignment)(const fc2vr::alignment::Weapon&,const fc2vr::alignment::Sliders&);
    bool (*alignInPlay)();
    unsigned (*setupVersion)();
    bool (*saveSetup)(const setup::Choices*,int weaponHand); // null keeps the player's current settings
    const wchar_t* (*requestHandFit)(bool title)=nullptr;
    const wchar_t* (*handFitNotice)()=nullptr;
    bool (*titleFitContext)()=nullptr;
};

using PatchFn = bool (*)(uintptr_t, const uint8_t*, size_t, void*, void**);

// Verified GOG and Steam 1.03. Unsupported images fail before any patch is attempted.
// Adds a real Options row and native Magma controls, not an OpenXR overlay.
bool Install(uintptr_t duniaBase, PatchFn patch, Callbacks callbacks);

// Jackal Fix appends its native row through the Options detour already owned here.
const void* OptionsBuildSite();
void SetOptionsExtension(void (__cdecl* append)(void*));

// The title notebook shares an action map with loading screens. Its active
// native page must be attached to the menu input owner.
bool MenuOwnsInput();
bool SplashOwnsInput();
uint32_t PointerPage();
void SubmitPointer(uint32_t page,float u,float v,uint64_t generation,bool press);
// Either grip focuses the stock options navbar. The left stick moves, A activates,
// and B or stick up returns to the options list.
bool RouteOptionsFooter(float grip, float horizontal, float vertical, bool accept, bool back);
void ResetOptionsFooter();
unsigned OptionsFooterSelection();
bool FitPageVisible();
bool TitlePageVisible();
void StartFitWorld(bool returnToTitle);
// A native two-choice campaign message currently owns the loading/title action map.
bool MissionPromptOwnsInput();
// The retail dealer uses the pause action map and has two distinct button layouts.
fc2vr::dealer::Page DealerPage();
void UpdateDealerAdvert(bool menu);
// Render-side visibility also records transitions for capture diagnostics.
bool MenuVisibleForCapture();

} // namespace notebook
