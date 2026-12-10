#pragma once
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include "gameplay_bindings.h"

namespace notebook {
enum class Page { Root, Comfort, Controls, Hud, Shadows, Bindings, Movement, Vehicles, Weapons, Picture, Gameplay, BindingHelp, Immersion, Count };
enum class Id {
    Turning, SmoothSpeed, Height, Cinematic, SteadyCamera,
    MovementDirection, FullTurn, StickPitch, ScopeNeedsGrip, ThrowArc, ThrowArcRight, PhysicalGrenades,
    GripInteract, Flashlight, Rumble, HoldLostTracking,
    HudScale, MenuDistance, MenuWidth, HidePrompts, HideHurt, AmmoPanel, GrenadePanel,
    MapClock, Clock24, MapHealth, ReticleDot, ScopeCrosshair,
    ShadowExpanded, ShadowReach, ShareShadows,
    BindReload, BindUse, BindWeaponCycle, BindMap, BindGrenade, BindJump, BindCrouch, BindHeal, ManualPump, RoomScale, ArmSwingSprint, MotionSteering, SteeringDirect, SteeringLock, HandbrakeA, SteadyHands, FreezeReload, NoIdle, QuestAlignment, MacheteHits, ContactPush, TurretMotion, TurretInvert, Climbing, NpcGrab, NoColorFilter, NoRimLight, HeadsetBodyYaw, GrassHeadYawFix, DesktopMirror, CullMode, MalariaAttacks, UnlimitedPills, ProtectBuggy, ProtectGlider, ProtectATV, WeaponGrip, HolsterLayout, HolsterReach, HolsterHipDepth, HolsterHaptics, SpasPump, ChargingInput, HideStatusHud, TutorialCards, PistolReload, RifleReload, ShotgunReload, PhysicalUnjam, ManualRepair, MacheteTrigger, RadioDisplay, RadioControls, Count
};
constexpr size_t kSettingCount=size_t(Id::Count);
// Two words keep page/changed masks lossless as the settings catalogue grows.
struct Mask {
    uint64_t low=0,high=0;
    constexpr Mask(uint64_t l=0,uint64_t h=0):low(l),high(h){}
    constexpr explicit operator bool() const { return low || high; }
    constexpr Mask operator&(Mask b) const {return {low&b.low,high&b.high};}
    constexpr Mask operator|(Mask b) const {return {low|b.low,high|b.high};}
    constexpr Mask operator~() const {return {~low,~high};}
    constexpr bool operator==(Mask b) const {return low==b.low && high==b.high;}
    constexpr bool operator!=(Mask b) const {return !(*this==b);}
    Mask& operator|=(Mask b) {*this=*this|b;return *this;}
    Mask& operator&=(Mask b) {*this=*this&b;return *this;}
};
static_assert(kSettingCount<=128,"Extend notebook masks before adding more settings");
constexpr Mask Bit(Id id) {return unsigned(id)<64?Mask{uint64_t(1)<<unsigned(id),0}:Mask{0,uint64_t(1)<<(unsigned(id)-64)};}
enum class Kind { Toggle, Slider, Choice };
struct Definition {
    Id id; Page page; const char* key; const wchar_t* label; Kind kind;
    int minimum,maximum,initial; float divisor;
    const wchar_t* const* choices=nullptr;
};
inline constexpr const wchar_t* kStatusHudLabels[]={L"Original floating",L"Wrist and map"};
inline constexpr const wchar_t* kQuestAlignmentLabels[]={L"Off",L"Automatic",L"Force Quest / Touch"};
inline constexpr const wchar_t* kTurningLabels[]={L"Smooth",L"30 degrees",L"45 degrees",L"60 degrees",L"90 degrees"};
inline constexpr int kTurningAngles[]={0,30,45,60,90};
inline constexpr const wchar_t* kMovementLabels[]={L"Body direction",L"Head direction"};
inline constexpr const wchar_t* kCrosshairLabels[]={L"None",L"Duplex",L"Mil dots"};
inline constexpr const wchar_t* kCoverageLabels[]={L"Reduced",L"Expanded"};
inline constexpr const wchar_t* kGripLabels[]={L"Sticky",L"Hold to grab"};
inline constexpr const wchar_t* kHolsterLabels[]={L"Classic cycling",L"Separate shoulders"};
inline constexpr const wchar_t* kChargingLabels[]={L"Grip",L"Trigger"};
inline constexpr const wchar_t* kPumpLabels[]={L"Automatic",L"Manual"};
inline constexpr const wchar_t* kBodyYawLabels[]={L"Off",L"Relaxed",L"Direct"};
inline constexpr const wchar_t* kBindingLabels[]={L"Off",L"Left X",L"Left Y",L"Right A",L"Right B",L"Left trigger",L"Right stick up",L"Right stick down",L"Right stick click"};
inline constexpr const wchar_t* kCullLabels[]={L"Wide: lower detail",L"Wide: full detail",L"Game camera",L"Experimental"};
inline constexpr Definition kDefinitions[]={
    {Id::Turning,Page::Comfort,"SnapTurn",L"Turning",Kind::Choice,0,4,2,1,kTurningLabels},
    {Id::SmoothSpeed,Page::Comfort,"SmoothTurnSpeed",L"Smooth turn speed (%)",Kind::Slider,20,300,100,100},
    {Id::Height,Page::Comfort,"HeightOffset",L"Height adjustment (cm)",Kind::Slider,-30,30,0,100},
    {Id::Cinematic,Page::Comfort,"CinematicPanels",L"Cinematic comfort panel",Kind::Toggle,0,1,0,1},
    {Id::SteadyCamera,Page::Comfort,"SteadyCamera",L"Steady camera while running",Kind::Toggle,0,1,0,1},
    {Id::MovementDirection,Page::Movement,"MovementDirection",L"Walking direction",Kind::Choice,0,1,1,1,kMovementLabels},
    {Id::FullTurn,Page::Movement,"TurnFullSpeed",L"Full-speed smooth turning",Kind::Toggle,0,1,1,1},
    {Id::StickPitch,Page::Movement,"TurnStickPitch",L"Right stick tilts the view",Kind::Toggle,0,1,0,1},
    {Id::ScopeNeedsGrip,Page::Weapons,"ScopeNeedsGrip",L"Two-hand grip to use sights",Kind::Toggle,0,1,1,1},
    {Id::ThrowArc,Page::Controls,"ThrowArc",L"Throwing arc",Kind::Toggle,0,1,1,1},
    {Id::ThrowArcRight,Page::Controls,"ThrowArcRight",L"Right hand can throw",Kind::Toggle,0,1,1,1},
    {Id::PhysicalGrenades,Page::Controls,"PhysicalGrenades",L"Chest grab and physical throw",Kind::Toggle,0,1,1,1},
    {Id::GripInteract,Page::Controls,"GripInteract",L"Empty grip interacts",Kind::Toggle,0,1,1,1},
    {Id::Flashlight,Page::Controls,"Flashlight",L"Flashlight gesture",Kind::Toggle,0,1,0,1},
    {Id::Rumble,Page::Controls,"ControllerRumble",L"Controller rumble (%)",Kind::Slider,0,100,100,100},
    {Id::HoldLostTracking,Page::Controls,"HoldLostTracking",L"Hold hand on tracking loss",Kind::Toggle,0,1,1,1},
    {Id::HudScale,Page::Hud,"HudScale",L"HUD size (%)",Kind::Slider,50,120,80,100},
    {Id::MenuDistance,Page::Hud,"MenuDistance",L"Notebook distance (dm)",Kind::Slider,15,60,25,10},
    {Id::MenuWidth,Page::Hud,"MenuWidth",L"Notebook width (dm)",Kind::Slider,12,50,22,10},
    {Id::HidePrompts,Page::Hud,"HideInteractionPrompts",L"Hide interaction icons",Kind::Toggle,0,1,1,1},
    {Id::HideHurt,Page::Hud,"HideHurtOverlay",L"Hide damage feedback",Kind::Toggle,0,1,0,1},
    {Id::AmmoPanel,Page::Hud,"AmmoPanel",L"Wrist ammo",Kind::Toggle,0,1,1,1},
    {Id::GrenadePanel,Page::Hud,"GrenadePanel",L"Wrist throwable count",Kind::Toggle,0,1,1,1},
    {Id::MapClock,Page::Hud,"MapClock",L"Map clock",Kind::Toggle,0,1,1,1},
    {Id::Clock24,Page::Hud,"MapClock24h",L"24-hour clock",Kind::Toggle,0,1,0,1},
    {Id::MapHealth,Page::Hud,"MapHealth",L"Map health and syrettes",Kind::Toggle,0,1,1,1},
    {Id::ReticleDot,Page::Hud,"ReticleDot",L"Aiming dot",Kind::Toggle,0,1,1,1},
    {Id::ScopeCrosshair,Page::Hud,"ScopeCrosshair",L"Scope reticle",Kind::Choice,0,2,2,1,kCrosshairLabels},
    {Id::ShadowExpanded,Page::Shadows,"ShadowExpanded",L"Shadow coverage",Kind::Choice,0,1,0,1,kCoverageLabels},
    {Id::ShadowReach,Page::Shadows,"ShadowRadialScale",L"Expanded sharp reach (m)",Kind::Slider,20,200,140,20},
    {Id::ShareShadows,Page::Shadows,"ShareShadows",L"Shared shadow maps",Kind::Toggle,0,1,1,1},
    {Id::BindReload,Page::Bindings,"BindReload",L"Reload / hold to unjam",Kind::Choice,0,8,4,1,kBindingLabels},
    {Id::BindUse,Page::Bindings,"BindUse",L"Use / action",Kind::Choice,0,8,3,1,kBindingLabels},
    {Id::BindWeaponCycle,Page::Bindings,"BindWeaponCycle",L"Cycle / swap weapon",Kind::Choice,0,8,8,1,kBindingLabels},
    {Id::BindMap,Page::Bindings,"BindMap",L"Map",Kind::Choice,0,8,2,1,kBindingLabels},
    {Id::BindGrenade,Page::Bindings,"BindGrenade",L"Grenade",Kind::Choice,0,8,5,1,kBindingLabels},
    {Id::BindJump,Page::Bindings,"BindJump",L"Jump",Kind::Choice,0,8,6,1,kBindingLabels},
    {Id::BindCrouch,Page::Bindings,"BindCrouch",L"Crouch",Kind::Choice,0,8,7,1,kBindingLabels},
    {Id::BindHeal,Page::Bindings,"BindHeal",L"Heal / throwable type",Kind::Choice,0,8,1,1,kBindingLabels},
    {Id::ManualPump,Page::Weapons,"ManualShotgunPump",L"Ithaca pump",Kind::Choice,0,1,1,1,kPumpLabels},
    {Id::RoomScale,Page::Movement,"RoomScale",L"Room-scale walking",Kind::Toggle,0,1,1,1},
    {Id::ArmSwingSprint,Page::Movement,"ArmSwingSprint",L"Arm-swing sprint",Kind::Toggle,0,1,1,1},
    {Id::MotionSteering,Page::Vehicles,"MotionSteering",L"Grip steering wheel",Kind::Toggle,0,1,1,1},
    {Id::SteeringDirect,Page::Vehicles,"MotionSteeringDirect",L"Direct wheel response",Kind::Toggle,0,1,1,1},
    {Id::SteeringLock,Page::Vehicles,"SteeringFullLockDegrees",L"Wheel full lock (degrees)",Kind::Slider,30,180,45,1},
    {Id::HandbrakeA,Page::Vehicles,"DrivingHandbrakeOnA",L"A button is handbrake",Kind::Toggle,0,1,1,1},
    {Id::SteadyHands,Page::Weapons,"SteadyHands",L"Steady weapon and hands",Kind::Toggle,0,1,0,1},
    {Id::FreezeReload,Page::Weapons,"FreezeReload",L"Hold gun for reload / jam",Kind::Toggle,0,1,1,1},
    {Id::NoIdle,Page::Weapons,"NoIdleAnimation",L"Skip weapon inspection",Kind::Toggle,0,1,1,1},
    {Id::QuestAlignment,Page::Controls,"QuestControllerAlignment",L"Quest hand alignment",Kind::Choice,0,2,1,1,kQuestAlignmentLabels},
    {Id::MacheteHits,Page::Weapons,"MacheteHits",L"Physical machete hits",Kind::Toggle,0,1,1,1},
    {Id::ContactPush,Page::Controls,"ContactPush",L"Hands push objects",Kind::Toggle,0,1,1,1},
    {Id::TurretMotion,Page::Vehicles,"TurretMotionAim",L"Grip and aim mounted guns",Kind::Toggle,0,1,1,1},
    {Id::TurretInvert,Page::Vehicles,"TurretMotionInvertY",L"Lower hands to raise barrel",Kind::Toggle,0,1,1,1},
    {Id::Climbing,Page::Movement,"Climbing",L"Grip surfaces to climb",Kind::Toggle,0,1,1,1},
    {Id::NpcGrab,Page::Controls,"NpcGrab",L"Grab NPCs",Kind::Toggle,0,1,1,1},
    {Id::NoColorFilter,Page::Picture,"NoColorFilter",L"Remove brown colour filter",Kind::Toggle,0,1,0,1},
    {Id::NoRimLight,Page::Picture,"NoRimLight",L"Remove character rim light",Kind::Toggle,0,1,0,1},
    {Id::HeadsetBodyYaw,Page::Movement,"HeadsetBodyYaw",L"Body follows head",Kind::Choice,0,2,1,1,kBodyYawLabels},
    {Id::GrassHeadYawFix,Page::Picture,"GrassHeadYawFix",L"Steady grass when turning",Kind::Toggle,0,1,1,1},
    {Id::DesktopMirror,Page::Picture,"DesktopMirror",L"Desktop mirror",Kind::Toggle,0,1,0,1},
    {Id::CullMode,Page::Picture,"CullMode",L"Stereo visibility",Kind::Choice,0,3,1,1,kCullLabels},
    {Id::MalariaAttacks,Page::Gameplay,"MalariaAttacks",L"Timed malaria attacks",Kind::Toggle,0,1,1,1},
    {Id::UnlimitedPills,Page::Gameplay,"UnlimitedPills",L"Unlimited malaria pills",Kind::Toggle,0,1,0,1},
    {Id::ProtectBuggy,Page::Gameplay,"IndestructibleBuggy",L"Indestructible dune buggy",Kind::Toggle,0,1,0,1},
    {Id::ProtectGlider,Page::Gameplay,"IndestructibleGlider",L"Indestructible hang glider",Kind::Toggle,0,1,0,1},
    {Id::ProtectATV,Page::Gameplay,"IndestructibleATV",L"Indestructible ATV",Kind::Toggle,0,1,0,1},
    {Id::WeaponGrip,Page::Weapons,"WeaponGripMode",L"Weapon grip",Kind::Choice,0,1,1,1,kGripLabels},
    {Id::HolsterLayout,Page::Weapons,"HolsterLayout",L"Holster layout",Kind::Choice,0,1,1,1,kHolsterLabels},
    {Id::HolsterReach,Page::Weapons,"HolsterReachScale",L"Holster reach size (%)",Kind::Slider,75,150,100,100},
    {Id::HolsterHipDepth,Page::Weapons,"HolsterHipDepth",L"Hip below headset (cm)",Kind::Slider,45,95,70,100},
    {Id::HolsterHaptics,Page::Weapons,"HolsterHaptics",L"Holster feedback",Kind::Toggle,0,1,1,1},
    {Id::SpasPump,Page::Weapons,"ManualSpasPump",L"SPAS-12 pump",Kind::Choice,0,1,1,1,kPumpLabels},
    {Id::ChargingInput,Page::Weapons,"ChargingInput",L"Slide and bolt input",Kind::Choice,0,1,0,1,kChargingLabels},
    {Id::HideStatusHud,Page::Hud,"HideStatusHud",L"Status display",Kind::Choice,0,1,1,1,kStatusHudLabels},
    {Id::TutorialCards,Page::Hud,"VRTutorials",L"VR tutorial cards",Kind::Toggle,0,1,1,1},
    {Id::PistolReload,Page::Gameplay,"ManualPistolReload",L"Manual pistol reloads",Kind::Toggle,0,1,1,1},
    {Id::RifleReload,Page::Gameplay,"ManualRifleReload",L"Manual rifle reloads",Kind::Toggle,0,1,1,1},
    {Id::ShotgunReload,Page::Gameplay,"ManualShotgunReload",L"Manual shotgun loading",Kind::Toggle,0,1,1,1},
    {Id::PhysicalUnjam,Page::Gameplay,"PhysicalUnjam",L"Clear jams by hand",Kind::Toggle,0,1,1,1},
    {Id::ManualRepair,Page::Vehicles,"ManualVehicleRepair",L"Repair vehicles by hand",Kind::Toggle,0,1,1,1},
    {Id::MacheteTrigger,Page::Controls,"MacheteTriggerAttack",L"Machete trigger attack",Kind::Toggle,0,1,0,1},
    {Id::RadioDisplay,Page::Immersion,"RadioDisplay",L"Radio display",Kind::Toggle,0,1,1,1},
    {Id::RadioControls,Page::Immersion,"RadioControls",L"Radio controls",Kind::Toggle,0,1,1,1}
};
static_assert(sizeof(kDefinitions)/sizeof(kDefinitions[0])==kSettingCount,"Every setting needs metadata");
struct Values {
    std::array<int,kSettingCount> values{};
    int& operator[](Id id) { return values[size_t(id)]; }
    int operator[](Id id) const { return values[size_t(id)]; }
};
inline constexpr Id kBindingIds[]={Id::BindReload,Id::BindUse,Id::BindWeaponCycle,Id::BindMap,
    Id::BindGrenade,Id::BindJump,Id::BindCrouch,Id::BindHeal};
static_assert(sizeof(kBindingIds)/sizeof(kBindingIds[0])==fc2vr::gameplay_bindings::kActionCount,
              "Every gameplay action needs a notebook binding");
inline fc2vr::gameplay_bindings::Bindings ReadBindings(const Values& values) {
    fc2vr::gameplay_bindings::Bindings bindings;
    for(size_t i=0;i<fc2vr::gameplay_bindings::kActionCount;++i)
        bindings.values[i]=fc2vr::gameplay_bindings::Input(values[kBindingIds[i]]);
    return bindings;
}
inline void WriteBindings(Values& values,const fc2vr::gameplay_bindings::Bindings& bindings) {
    for(size_t i=0;i<fc2vr::gameplay_bindings::kActionCount;++i)
        values[kBindingIds[i]]=int(bindings.values[i]);
}
inline Values Defaults() { Values v;for(const auto& d:kDefinitions) v[d.id]=d.initial;return v; }
inline const Definition& Def(Id id) { return kDefinitions[size_t(id)]; }
inline Mask PageMask(Page page) { Mask m=0;for(const auto& d:kDefinitions) if(d.page==page) m|=Bit(d.id);return m; }
inline Mask Changed(const Values& a,const Values& b,Mask mask=~Mask{}) {
    Mask m=0;for(const auto& d:kDefinitions) if((mask&Bit(d.id)) && a[d.id]!=b[d.id]) m|=Bit(d.id);return m;
}
inline bool Valid(const Values& v,Mask mask=~Mask{}) {
    for(const auto& d:kDefinitions) if((mask&Bit(d.id)) && (v[d.id]<d.minimum || v[d.id]>d.maximum)) return false;
    return true;
}
inline void Merge(Values& target,const Values& source,Mask mask) {
    for(const auto& d:kDefinitions) if(mask&Bit(d.id)) target[d.id]=source[d.id];
}
inline float NativeValue(Id id,int value) {
    return id==Id::Turning?float(kTurningAngles[value]):float(value)/Def(id).divisor;
}
inline int DisplayValue(Id id,float value) {
    const auto& d=Def(id);if(!std::isfinite(value)) return d.initial;
    if(id==Id::Turning) { int best=0;for(int i=1;i<5;++i) if(std::fabs(value-kTurningAngles[i])<std::fabs(value-kTurningAngles[best])) best=i;return best; }
    if(d.kind==Kind::Toggle) return value!=0?1:0;
    const float scaled=value*d.divisor;
    if(scaled<=d.minimum) return d.minimum;if(scaled>=d.maximum) return d.maximum;
    return int(std::lround(scaled));
}
inline std::string IniValue(Id id,int value) {
    char text[32];std::snprintf(text,sizeof text,"%.4g",double(NativeValue(id,value)));return text;
}
inline const char* PageName(Page p) {
    constexpr const char* names[]={"FC2VR_PAGE","FC2VR_COMFORT","FC2VR_CONTROLS","FC2VR_HUD","FC2VR_SHADOWS","FC2VR_BINDINGS","FC2VR_MOVEMENT","FC2VR_VEHICLES","FC2VR_WEAPONS","FC2VR_PICTURE","FC2VR_GAMEPLAY","FC2VR_BTNHELP","FC2VR_IMMERSION"};
    return names[size_t(p)];
}
inline const wchar_t* PageTitle(Page p) {
    constexpr const wchar_t* names[]={L"VR Settings",L"Comfort",L"Hands and interaction",L"HUD and notebook",L"Shadows",L"Button mapping",L"Movement",L"Vehicles",L"Weapons",L"Picture",L"Gameplay",L"Button guide",L"Radio"};
    return names[size_t(p)];
}
}
