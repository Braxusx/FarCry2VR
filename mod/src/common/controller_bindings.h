#pragma once
#include "controller_alignment.h"
#include <cmath>
#include <cstring>
#include <cstddef>

namespace fc2vr::controllers {
enum class Layout { Touch, Index, Frame, Generic, Motion, Wand, AB };
struct Profile {
    const char* path;
    Layout layout;
    const char* extension=nullptr;
    bool digitalGrip=false;
    bool gripSurface=false;
    bool NeedsChord() const { return layout==Layout::Generic || layout==Layout::Index || layout==Layout::Wand; }
};
// OpenXR 1.0 core profiles plus runtime-advertised extensions. The loader
// doesn't need newer types or entry points to negotiate these profile strings.
inline constexpr Profile profiles[]={
    {LegacyTouch,Layout::Touch},
    // Additional core profiles suggested only for Link on OpenXR 1.1.
    {LinkTouchProfiles[0].path,Layout::Touch,nullptr,false,true},
    {LinkTouchProfiles[1].path,Layout::Touch,nullptr,false,true},
    {LinkTouchProfiles[2].path,Layout::Touch,nullptr,false,true},
    {LinkTouchProfiles[3].path,Layout::Touch,nullptr,false,true},
    {"/interaction_profiles/valve/index_controller",Layout::Index},
    {"/interaction_profiles/htc/vive_controller",Layout::Wand,nullptr,true},
    {"/interaction_profiles/microsoft/motion_controller",Layout::Motion,nullptr,true},
    {"/interaction_profiles/khr/generic_controller",Layout::Generic,"XR_KHR_generic_controller",false,true},
    {"/interaction_profiles/valve/frame_controller_valve",Layout::Frame,"XR_VALVE_frame_controller_interaction"},
    {"/interaction_profiles/htc/vive_cosmos_controller",Layout::Touch,"XR_HTC_vive_cosmos_controller_interaction",true},
    {"/interaction_profiles/htc/vive_focus3_controller",Layout::Touch,"XR_HTC_vive_focus3_controller_interaction"},
    {"/interaction_profiles/hp/mixed_reality_controller",Layout::Touch,"XR_EXT_hp_mixed_reality_controller"},
    {"/interaction_profiles/samsung/odyssey_controller",Layout::Motion,"XR_EXT_samsung_odyssey_controller",true},
    {"/interaction_profiles/bytedance/pico4_controller",Layout::Touch,"XR_BD_controller_interaction"},
    {"/interaction_profiles/bytedance/pico_neo3_controller",Layout::Touch,"XR_BD_controller_interaction"},
    {"/interaction_profiles/bytedance/pico_ultra_controller_bd",Layout::Touch,"XR_BD_ultra_controller_interaction",false,true},
    {"/interaction_profiles/varjo/xr-4_controller",Layout::AB,"XR_VARJO_xr4_controller_interaction",true},
    {"/interaction_profiles/oppo/mr_controller_oppo",Layout::Touch,"XR_OPPO_controller_interaction"},
    {"/interaction_profiles/yvr/touch_controller_yvr",Layout::Touch,"XR_YVR_controller_interaction",true}
};
inline constexpr size_t profileCount=sizeof profiles/sizeof *profiles;
inline const Profile* FindProfile(const char* path) {
    for(const auto& profile:profiles) if(!std::strcmp(profile.path,path)) return &profile;
    return nullptr;
}
struct ProfileExtensions {
    const char* names[profileCount]{};
    size_t count=0;
    bool Has(const char* name) const {
        if(!name)return true;
        for(size_t i=0;i<count;++i)if(!std::strcmp(name,names[i]))return true;
        return false;
    }
    void Offer(const char* name) {
        for(const auto& p:profiles) if(p.extension && !std::strcmp(p.extension,name) && !Has(name)) {
            names[count++]=p.extension;
            return;
        }
    }
};

enum class Action { Grip, Aim, Trigger, Squeeze, Stick, StickClick, Lower, Upper, Menu, Haptic,
                    GripClick, Pad, PadClick, ExtraLower, ExtraUpper, Palm, Bumper, View, Count };
template<class Add> void Bindings(const Profile& p,bool palm,Add add) {
    using A=Action;
    for(int h=0;h<2;++h) {
        add(A::Grip,h,"input/grip/pose");
        add(A::Aim,h,"input/aim/pose");
        add(A::Trigger,h,"input/trigger/value");
        if(p.digitalGrip)add(A::GripClick,h,"input/squeeze/click");
        else add(A::Squeeze,h,"input/squeeze/value");
        add(A::Haptic,h,"output/haptic");
        if(p.layout!=Layout::Wand) {
            add(A::Stick,h,"input/thumbstick");
            add(A::StickClick,h,"input/thumbstick/click");
        }
        switch(p.layout) {
        case Layout::Motion:
        case Layout::Wand:
            add(A::Pad,h,"input/trackpad");
            add(A::PadClick,h,"input/trackpad/click");
            add(p.layout==Layout::Wand ? A::Upper : A::Menu,h,"input/menu/click");
            break;
        case Layout::Frame:
            add(A::Lower,h,h?"input/a/click":"input/dpad_down/click");
            add(A::Upper,h,h?"input/b/click":"input/dpad_up/click");
            add(A::ExtraLower,h,h?"input/x/click":"input/dpad_left/click");
            add(A::ExtraUpper,h,h?"input/y/click":"input/dpad_right/click");
            add(h?A::Menu:A::View,h,h?"input/menu/click":"input/view/click");
            add(A::Bumper,h,"input/bumper/click");
            break;
        case Layout::Generic:
            add(A::Lower,h,"input/primary/click");
            add(A::Upper,h,"input/secondary/click");
            break;
        default:
            add(A::Lower,h,h || p.layout!=Layout::Touch?"input/a/click":"input/x/click");
            add(A::Upper,h,h || p.layout!=Layout::Touch?"input/b/click":"input/y/click");
            if(!h && !p.NeedsChord())add(A::Menu,h,"input/menu/click");
        }
    }
    // Valve's published Frame profile has no palm component.
    if(palm && p.layout!=Layout::Frame)
        for(int h=0;h<2;++h)add(A::Palm,h,p.gripSurface?"input/grip_surface/pose":"input/palm_ext/pose");
}

// Keep the selected button until release, even if the thumb moves across
// the pad. A wand's outer click serves as the stick press while moving.
struct PadPress {
    enum Key { None, Lower, Upper, Stick } held=None;
    Key Update(Layout layout,bool click,float x,float y) {
        if(!click)held=None;
        else if(held==None)held=layout==Layout::Wand ? (x*x+y*y>.09f?Stick:Lower) : (y>0?Upper:Lower);
        return held;
    }
};
} // namespace fc2vr::controllers
