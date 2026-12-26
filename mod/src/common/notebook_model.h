#pragma once
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include "gameplay_bindings.h"
#include "nitro_audio.h"

namespace notebook {
enum class Page { Root, Comfort, Controls, Hud, Reloading, Bindings, Movement, Vehicles, Weapons, Picture, Gameplay, BindingHelp, Sights, GpsAlerts, Nitro, Mods, Count };
enum class Id {
    Turning, SmoothSpeed, FullTurn, StickPitch, Height, Cinematic, SteadyCamera,
    MovementDirection, HeadsetBodyYaw, RoomScale, ArmSwingSprint, Climbing,
    GripInteract, ContactPush, NpcGrab, Flashlight, Rumble, QuestAlignment, HandSmoothing,
    BindReload, BindUse, BindWeaponCycle, BindMap, BindGrenade, BindJump, BindCrouch, BindHeal,
    WeaponGrip, HolsterLayout, HolsterReach, HolsterHipDepth, HolsterHaptics, MacheteHits, MacheteTrigger, PhysicalGrenades, ThrowArc,
    PistolReload, RifleReload, ShotgunReload, ManualCrossbowReload, ManualPump, SpasPump, ChargingInput, PhysicalUnjam,
    SniperVirtualGunstock, ScopeNeedsGrip, PhysicalScopes, ScopeCrosshair, ReticleDot,
    MotionSteering, SteeringLock, HandbrakeA, TurretMotion, TurretInvert, ManualRepair, DriverSidearm, VehicleSpeedBoost, VehicleDamageReduction,
    HudScale, MenuDistance, MenuWidth, TutorialCards, HideStatusHud, AmmoPanel, GrenadePanel, MapHealth, MapClock, Clock24, HidePrompts, HideHurt,
    CullMode, ShadowExpanded, ShadowReach, ShareShadows, NoColorFilter, NoRimLight, DesktopMirror, CleanHud, RemoveRescueFilter,
    OutpostCooldown, MalariaAttacks, UnlimitedPills, ProtectBuggy, ProtectGlider, ProtectATV, WeaponHand, RadioControls, RadioDisplay,
    BindSprint, BindPrimary, BindSecondary, BindSpecial, BindMelee, BindFlashlight, BindThrowable,
    GpsAlerts, NitroEnabled, NitroPercent, NitroBurst, NitroCooldown, NitroGesture, NitroSoundVolume,
    JackalFix,
    Wristwatch, WristwatchPosition, MapAlternative, RadioAfterExit, CheatGodMode, CheatUnlimitedAmmo, CheatNoGunJam, CheatUnlockAllWeapons, CheatUnlimitedDiamonds,
    HideBody, GoingProne, FanEnabled, FanPercent, FanBurst,
    Count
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
inline constexpr const wchar_t* kTurnResponse[]={L"Proportional",L"Full speed"};
inline constexpr int kTurningAngles[]={0,30,45,60,90};
inline constexpr const wchar_t* kMovementLabels[]={L"Body direction",L"Head direction"};
inline constexpr const wchar_t* kCrosshairLabels[]={L"None",L"Duplex",L"Mil dots"};
inline constexpr const wchar_t* kCoverageLabels[]={L"Reduced",L"Expanded"};
inline constexpr const wchar_t* kGripLabels[]={L"Sticky",L"Hold to grab"};
inline constexpr const wchar_t* kHolsterLabels[]={L"Classic cycling",L"Separate shoulders"};
inline constexpr const wchar_t* kThrowHands[]={L"Off",L"Support hand",L"Either hand"};
constexpr int ArcThrowHands(bool arcEnabled,bool rightEnabled) {return arcEnabled ? (rightEnabled ? 2 : 1) : 0;}
inline constexpr const wchar_t* kChargingLabels[]={L"Grip",L"Trigger"};
inline constexpr const wchar_t* kPumpLabels[]={L"Automatic",L"Manual"};
inline constexpr const wchar_t* kBodyYawLabels[]={L"Off",L"Relaxed",L"Direct"};
inline constexpr const wchar_t* kBindingLabels[]={L"Off",L"Left X",L"Left Y",L"Right A",L"Right B",L"Support trigger",L"Right stick up",L"Right stick down",L"Right stick click",
    L"Left stick click",L"D-pad left",L"D-pad right",L"Right X",L"Right Y",L"Left bumper",L"Right bumper",L"View"};
inline constexpr int kLastButton=int(fc2vr::gameplay_bindings::Input::Count)-1;
static_assert(std::size(kBindingLabels)==size_t(kLastButton+1));
inline constexpr const wchar_t* kCullLabels[]={L"Wide: lower detail",L"Wide: full detail",L"Game camera",L"Wide projection (experimental)"};
inline constexpr const wchar_t* kWeaponHands[]={L"Right",L"Left"};
inline constexpr const wchar_t* kNitroGestures[]={L"Hold Down (1 sec)",L"Up Up (1.2 sec)",L"Down Down (1.2 sec)"};
inline constexpr const wchar_t* kWatchPositions[]={L"Watch On Bottom",L"Watch On Top"};
inline constexpr Definition kDefinitions[]={
    {Id::Turning,Page::Comfort,"SnapTurn",L"Turning style",Kind::Choice,0,4,0,1,kTurningLabels},
    {Id::SmoothSpeed,Page::Comfort,"SmoothTurnSpeed",L"Smooth turn speed (%)",Kind::Slider,20,300,100,100},
    {Id::FullTurn,Page::Comfort,"TurnFullSpeed",L"Smooth turn stick response",Kind::Choice,0,1,1,1,kTurnResponse},
    {Id::StickPitch,Page::Comfort,"TurnStickPitch",L"Right stick tilts the view",Kind::Toggle,0,1,0,1},
    {Id::Height,Page::Comfort,"HeightOffset",L"Height adjustment (cm)",Kind::Slider,-30,30,0,100},
    {Id::Cinematic,Page::Comfort,"CinematicPanels",L"Cinematic comfort panel",Kind::Toggle,0,1,0,1},
    {Id::SteadyCamera,Page::Comfort,"SteadyCamera",L"Steady camera while running",Kind::Toggle,0,1,0,1},
    {Id::MovementDirection,Page::Movement,"MovementDirection",L"Walking direction",Kind::Choice,0,1,1,1,kMovementLabels},
    {Id::HeadsetBodyYaw,Page::Movement,"HeadsetBodyYaw",L"Body follows head",Kind::Choice,0,2,1,1,kBodyYawLabels},
    {Id::RoomScale,Page::Movement,"RoomScale",L"Room-scale walking",Kind::Toggle,0,1,1,1},
    {Id::ArmSwingSprint,Page::Movement,"ArmSwingSprint",L"Arm-swing sprint",Kind::Toggle,0,1,1,1},
    {Id::Climbing,Page::Movement,"Climbing",L"Grip surfaces to climb",Kind::Toggle,0,1,1,1},
    {Id::GripInteract,Page::Controls,"GripInteract",L"Empty grip interacts",Kind::Toggle,0,1,1,1},
    {Id::ContactPush,Page::Controls,"ContactPush",L"Hands push objects",Kind::Toggle,0,1,1,1},
    {Id::NpcGrab,Page::Controls,"NpcGrab",L"Grab NPCs",Kind::Toggle,0,1,1,1},
    {Id::Flashlight,Page::Controls,"Flashlight",L"Flashlight gesture",Kind::Toggle,0,1,0,1},
    {Id::Rumble,Page::Controls,"ControllerRumble",L"Controller rumble (%)",Kind::Slider,0,100,100,100},
    {Id::QuestAlignment,Page::Controls,"QuestControllerAlignment",L"Quest hand alignment",Kind::Choice,0,2,1,1,kQuestAlignmentLabels},
    {Id::HandSmoothing,Page::Controls,"HandSmoothingStrength",L"Hand smoothing (%)",Kind::Slider,100,200,100,1},
    {Id::BindReload,Page::Bindings,"BindReload",L"Reload / unjam",Kind::Choice,0,kLastButton,4,1,kBindingLabels},
    {Id::BindUse,Page::Bindings,"BindUse",L"Use",Kind::Choice,0,kLastButton,3,1,kBindingLabels},
    {Id::BindWeaponCycle,Page::Bindings,"BindWeaponCycle",L"Cycle / swap",Kind::Choice,0,kLastButton,8,1,kBindingLabels},
    {Id::BindMap,Page::Bindings,"BindMap",L"Map",Kind::Choice,0,kLastButton,2,1,kBindingLabels},
    {Id::BindGrenade,Page::Bindings,"BindGrenade",L"Grenade",Kind::Choice,0,kLastButton,5,1,kBindingLabels},
    {Id::BindJump,Page::Bindings,"BindJump",L"Jump",Kind::Choice,0,kLastButton,6,1,kBindingLabels},
    {Id::BindCrouch,Page::Bindings,"BindCrouch",L"Crouch",Kind::Choice,0,kLastButton,7,1,kBindingLabels},
    {Id::BindHeal,Page::Bindings,"BindHeal",L"Heal",Kind::Choice,0,kLastButton,1,1,kBindingLabels},
    {Id::WeaponGrip,Page::Weapons,"WeaponGripMode",L"Weapon grip",Kind::Choice,0,1,1,1,kGripLabels},
    {Id::HolsterLayout,Page::Weapons,"HolsterLayout",L"Holster layout",Kind::Choice,0,1,1,1,kHolsterLabels},
    {Id::HolsterReach,Page::Weapons,"HolsterReachScale",L"Holster reach size (%)",Kind::Slider,75,150,100,100},
    {Id::HolsterHipDepth,Page::Weapons,"HolsterHipDepth",L"Hip below headset (cm)",Kind::Slider,45,95,70,100},
    {Id::HolsterHaptics,Page::Weapons,"HolsterHaptics",L"Holster vibration",Kind::Toggle,0,1,1,1},
    {Id::MacheteHits,Page::Weapons,"MacheteHits",L"Physical machete hits",Kind::Toggle,0,1,1,1},
    {Id::MacheteTrigger,Page::Weapons,"MacheteTriggerAttack",L"Machete trigger attack",Kind::Toggle,0,1,0,1},
    {Id::PhysicalGrenades,Page::Weapons,"PhysicalGrenades",L"Chest draw with body holsters",Kind::Toggle,0,1,1,1},
    {Id::ThrowArc,Page::Weapons,"ArcThrowHands",L"Arc throws without chest draw",Kind::Choice,0,2,2,1,kThrowHands},
    {Id::PistolReload,Page::Reloading,"ManualPistolReload",L"Manual pistol reloads",Kind::Toggle,0,1,1,1},
    {Id::RifleReload,Page::Reloading,"ManualRifleReload",L"Manual rifle reloads",Kind::Toggle,0,1,1,1},
    {Id::ShotgunReload,Page::Reloading,"ManualShotgunReload",L"Manual shotgun loading",Kind::Toggle,0,1,1,1},
    {Id::ManualCrossbowReload,Page::Reloading,"ManualCrossbowReload",L"Manual crossbow reload",Kind::Toggle,0,1,1,1},
    {Id::ManualPump,Page::Reloading,"ManualShotgunPump",L"Ithaca pump",Kind::Choice,0,1,1,1,kPumpLabels},
    {Id::SpasPump,Page::Reloading,"ManualSpasPump",L"SPAS-12 pump",Kind::Choice,0,1,1,1,kPumpLabels},
    {Id::ChargingInput,Page::Reloading,"ChargingInput",L"Slide and bolt grab button",Kind::Choice,0,1,0,1,kChargingLabels},
    {Id::PhysicalUnjam,Page::Reloading,"PhysicalUnjam",L"Clear jams by hand",Kind::Toggle,0,1,1,1},
    {Id::SniperVirtualGunstock,Page::Sights,"SniperVirtualGunstock",L"Sniper virtual gunstock",Kind::Toggle,0,1,0,1},
    {Id::ScopeNeedsGrip,Page::Sights,"ScopeNeedsGrip",L"Two hands to engage sights",Kind::Toggle,0,1,1,1},
    {Id::PhysicalScopes,Page::Sights,"PhysicalScopes",L"Magnified scope lenses",Kind::Toggle,0,1,1,1},
    {Id::ScopeCrosshair,Page::Sights,"ScopeCrosshair",L"Round scope reticle",Kind::Choice,0,2,2,1,kCrosshairLabels},
    {Id::ReticleDot,Page::Sights,"ReticleDot",L"Aiming dot",Kind::Toggle,0,1,1,1},
    {Id::MotionSteering,Page::Vehicles,"MotionSteering",L"Steer by gripping wheel",Kind::Toggle,0,1,1,1},
    {Id::SteeringLock,Page::Vehicles,"SteeringFullLockDegrees",L"Wheel full lock (degrees)",Kind::Slider,30,180,45,1},
    {Id::HandbrakeA,Page::Vehicles,"DrivingHandbrakeOnA",L"A button is handbrake",Kind::Toggle,0,1,1,1},
    {Id::TurretMotion,Page::Vehicles,"TurretMotionAim",L"Grip and aim mounted guns",Kind::Toggle,0,1,1,1},
    {Id::TurretInvert,Page::Vehicles,"TurretMotionInvertY",L"Lower hands to raise barrel",Kind::Toggle,0,1,1,1},
    {Id::ManualRepair,Page::Vehicles,"ManualVehicleRepair",L"Repair vehicles by hand",Kind::Toggle,0,1,1,1},
    {Id::DriverSidearm,Page::Vehicles,"DriverSidearm",L"Driver sidearm and speed hold",Kind::Toggle,0,1,0,1},
    {Id::VehicleSpeedBoost,Page::Vehicles,"PlayerVehicleSpeedBoost",L"Vehicle speed boost",Kind::Toggle,0,1,0,1},
    {Id::VehicleDamageReduction,Page::Vehicles,"PlayerVehicleDamageReduction",L"Vehicle damage reduction",Kind::Toggle,0,1,0,1},
    {Id::HudScale,Page::Hud,"HudScale",L"HUD size (%)",Kind::Slider,50,120,80,100},
    {Id::MenuDistance,Page::Hud,"MenuDistance",L"Notebook distance (dm)",Kind::Slider,15,60,25,10},
    {Id::MenuWidth,Page::Hud,"MenuWidth",L"Notebook width (dm)",Kind::Slider,12,50,22,10},
    {Id::TutorialCards,Page::Hud,"VRTutorials",L"VR tutorial cards",Kind::Toggle,0,1,1,1},
    {Id::HideStatusHud,Page::Hud,"HideStatusHud",L"Status display",Kind::Choice,0,1,1,1,kStatusHudLabels},
    {Id::AmmoPanel,Page::Hud,"AmmoPanel",L"Wrist ammo",Kind::Toggle,0,1,1,1},
    {Id::GrenadePanel,Page::Hud,"GrenadePanel",L"Wrist throwable count",Kind::Toggle,0,1,1,1},
    {Id::MapHealth,Page::Hud,"MapHealth",L"Map health and syrettes",Kind::Toggle,0,1,1,1},
    {Id::MapClock,Page::Hud,"MapClock",L"Map clock",Kind::Toggle,0,1,1,1},
    {Id::Clock24,Page::Hud,"MapClock24h",L"24-hour clock",Kind::Toggle,0,1,0,1},
    {Id::HidePrompts,Page::Hud,"HideInteractionPrompts",L"Hide interaction icons",Kind::Toggle,0,1,0,1},
    {Id::HideHurt,Page::Hud,"HideHurtOverlay",L"Hide damage feedback",Kind::Toggle,0,1,0,1},
    {Id::CullMode,Page::Picture,"CullMode",L"Stereo visibility",Kind::Choice,0,3,1,1,kCullLabels},
    {Id::ShadowExpanded,Page::Picture,"ShadowExpanded",L"Shadow coverage",Kind::Choice,0,1,0,1,kCoverageLabels},
    {Id::ShadowReach,Page::Picture,"ShadowRadialScale",L"Expanded shadow reach (m)",Kind::Slider,20,200,140,20},
    {Id::ShareShadows,Page::Picture,"ShareShadows",L"Shared shadow maps",Kind::Toggle,0,1,1,1},
    {Id::NoColorFilter,Page::Picture,"NoColorFilter",L"Remove brown colour filter",Kind::Toggle,0,1,0,1},
    {Id::NoRimLight,Page::Picture,"NoRimLight",L"Remove character rim light",Kind::Toggle,0,1,0,1},
    {Id::DesktopMirror,Page::Picture,"DesktopMirror",L"Desktop mirror",Kind::Toggle,0,1,0,1},
    {Id::CleanHud,Page::Picture,"TrailerMode",L"Clean HUD",Kind::Toggle,0,1,0,1},
    {Id::RemoveRescueFilter,Page::Picture,"RemoveRescueFilter",L"Remove buddy rescue filter",Kind::Toggle,0,1,0,1},
    {Id::OutpostCooldown,Page::Gameplay,"OutpostCooldown",L"Outpost cooldown (4 hours)",Kind::Toggle,0,1,0,1},
    {Id::MalariaAttacks,Page::Gameplay,"MalariaAttacks",L"Timed malaria attacks",Kind::Toggle,0,1,1,1},
    {Id::UnlimitedPills,Page::Gameplay,"UnlimitedPills",L"Unlimited malaria pills",Kind::Toggle,0,1,0,1},
    {Id::ProtectBuggy,Page::Gameplay,"IndestructibleBuggy",L"Indestructible dune buggy",Kind::Toggle,0,1,0,1},
    {Id::ProtectGlider,Page::Gameplay,"IndestructibleGlider",L"Indestructible hang glider",Kind::Toggle,0,1,0,1},
    {Id::ProtectATV,Page::Gameplay,"IndestructibleATV",L"Indestructible ATV",Kind::Toggle,0,1,0,1},
    {Id::WeaponHand,Page::Controls,"LeftHanded",L"Weapon hand",Kind::Choice,0,1,0,1,kWeaponHands},
    {Id::RadioControls,Page::Vehicles,"RadioControls",L"Vehicle radio",Kind::Toggle,0,1,1,1},
    {Id::RadioDisplay,Page::Vehicles,"RadioDisplay",L"Radio dashboard",Kind::Toggle,0,1,1,1},
    {Id::BindSprint,Page::Bindings,"BindSprint",L"Sprint",Kind::Choice,0,kLastButton,9,1,kBindingLabels},
    {Id::BindPrimary,Page::Bindings,"BindPrimary",L"Primary slot",Kind::Choice,0,kLastButton,10,1,kBindingLabels},
    {Id::BindSecondary,Page::Bindings,"BindSecondary",L"Sidearm slot",Kind::Choice,0,kLastButton,11,1,kBindingLabels},
    {Id::BindSpecial,Page::Bindings,"BindSpecial",L"Special slot",Kind::Choice,0,kLastButton,12,1,kBindingLabels},
    {Id::BindMelee,Page::Bindings,"BindMelee",L"Machete",Kind::Choice,0,kLastButton,13,1,kBindingLabels},
    {Id::BindFlashlight,Page::Bindings,"BindFlashlight",L"Flashlight",Kind::Choice,0,kLastButton,14,1,kBindingLabels},
    {Id::BindThrowable,Page::Bindings,"BindThrowable",L"Throwable type",Kind::Choice,0,kLastButton,15,1,kBindingLabels},
    {Id::GpsAlerts,Page::GpsAlerts,"GpsPursuitMarkers",L"Enemy alert detection",Kind::Toggle,0,1,0,1},
    {Id::NitroEnabled,Page::Nitro,"PlayerVehicleNitro",L"Land vehicle Nitro",Kind::Toggle,0,1,0,1},
    {Id::NitroPercent,Page::Nitro,"PlayerVehicleNitroPercent",L"Speed increase (%)",Kind::Slider,10,100,50,1},
    {Id::NitroBurst,Page::Nitro,"PlayerVehicleNitroBurstSeconds",L"Burst duration (seconds)",Kind::Slider,5,30,10,1},
    {Id::NitroCooldown,Page::Nitro,"PlayerVehicleNitroCooldownSeconds",L"Cooldown (seconds)",Kind::Slider,0,300,30,1},
    {Id::NitroGesture,Page::Nitro,"PlayerVehicleNitroGesture",L"Left stick activation",Kind::Choice,0,2,0,1,kNitroGestures},
    {Id::NitroSoundVolume,Page::Nitro,"PlayerVehicleNitroSoundVolume",L"Sound volume",Kind::Slider,0,
        fc2vr::nitro_audio::MaxVolume,fc2vr::nitro_audio::DefaultVolume,1},
    {Id::JackalFix,Page::Picture,"JackalFix.Enabled",L"Jackal Fix (restart required)",Kind::Toggle,0,1,1,1},
    {Id::Wristwatch,Page::Mods,"Wristwatch",L"Wristwatch",Kind::Toggle,0,1,0,1},
    {Id::WristwatchPosition,Page::Mods,"WristwatchPosition",L"Position",Kind::Choice,0,1,0,1,kWatchPositions},
    {Id::MapAlternative,Page::Mods,"MapAlternative",L"Map Alternative",Kind::Toggle,0,1,0,1},
    {Id::RadioAfterExit,Page::Vehicles,"RadioAfterExit",L"Radio after exit",Kind::Toggle,0,1,0,1},
    {Id::CheatGodMode,Page::Gameplay,"CheatGodMode",L"God Mode",Kind::Toggle,0,1,0,1},
    {Id::CheatUnlimitedAmmo,Page::Gameplay,"CheatUnlimitedAmmo",L"Unlimited Ammo",Kind::Toggle,0,1,0,1},
    {Id::CheatNoGunJam,Page::Gameplay,"CheatNoGunJam",L"No Gun Jam",Kind::Toggle,0,1,0,1},
    {Id::CheatUnlockAllWeapons,Page::Gameplay,"CheatUnlockAllWeapons",L"Unlock All Weapons",Kind::Toggle,0,1,0,1},
    {Id::CheatUnlimitedDiamonds,Page::Gameplay,"CheatUnlimitedDiamonds",L"Unlimited Diamonds",Kind::Toggle,0,1,0,1},
    {Id::HideBody,Page::Comfort,"HideBody",L"Hide Body",Kind::Toggle,0,1,0,1},
    {Id::GoingProne,Page::Comfort,"GoingProne",L"Going Prone",Kind::Toggle,0,1,0,1},
    {Id::FanEnabled,Page::Nitro,"FanBoatNitro",L"Fan boat Nitro",Kind::Toggle,0,1,0,1},
    {Id::FanPercent,Page::Nitro,"FanBoatNitroPercent",L"Fan boat speed increase (%)",Kind::Slider,10,100,50,1},
    {Id::FanBurst,Page::Nitro,"FanBoatNitroBurstSeconds",L"Fan boat duration (seconds)",Kind::Slider,5,30,10,1}
};
static_assert(sizeof(kDefinitions)/sizeof(kDefinitions[0])==kSettingCount,"Every setting needs metadata");
constexpr bool DefinitionsMatchIds() {
    for(size_t i=0;i<kSettingCount;++i) if(size_t(kDefinitions[i].id)!=i) return false;
    return true;
}
static_assert(DefinitionsMatchIds(),"Notebook definition order must match Id");
struct Values {
    std::array<int,kSettingCount> values{};
    int& operator[](Id id) { return values[size_t(id)]; }
    int operator[](Id id) const { return values[size_t(id)]; }
};
inline constexpr Id kBindingIds[]={Id::BindReload,Id::BindUse,Id::BindWeaponCycle,Id::BindMap,
    Id::BindGrenade,Id::BindJump,Id::BindCrouch,Id::BindHeal,
    Id::BindSprint, Id::BindPrimary, Id::BindSecondary, Id::BindSpecial, Id::BindMelee, Id::BindFlashlight, Id::BindThrowable};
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
template<class ReadFloat> inline int ConfiguredArcHands(ReadFloat read) {
    const int legacy=ArcThrowHands(read("ThrowArc",1)!=0,read("ThrowArcRight",1)!=0);
    return DisplayValue(Id::ThrowArc,read(Def(Id::ThrowArc).key,float(legacy)));
}

template<class ReadFloat> inline Values ReadConfiguredValues(ReadFloat read) {
    auto value=Defaults();
    for(const auto& d:kDefinitions) {
        if(d.id==Id::JackalFix) continue; // Loaded from [JackalFix] at process startup.
        if(d.id==Id::ThrowArc) {
            value[d.id]=ConfiguredArcHands(read);
            continue;
        }
        const auto parent=d.id==Id::SpasPump ? Id::ManualPump :
            d.id==Id::ManualCrossbowReload ? Id::RifleReload : d.id;
        const float native=read(d.key,parent==d.id ? NativeValue(d.id,d.initial) : -1.f);
        value[d.id]=parent!=d.id && native<0 ? value[parent] : DisplayValue(d.id,native);
    }
    return value;
}
inline std::string IniValue(Id id,int value) {
    char text[32];std::snprintf(text,sizeof text,"%.4g",double(NativeValue(id,value)));return text;
}
inline constexpr const char* PageName(Page p) {
    constexpr const char* names[]={"FC2VR_PAGE","FC2VR_COMFORT","FC2VR_CONTROLS","FC2VR_HUD","FC2VR_RELOAD","FC2VR_BINDINGS","FC2VR_MOVEMENT","FC2VR_VEHICLES","FC2VR_WEAPONS","FC2VR_PICTURE","FC2VR_GAMEPLAY","FC2VR_BTNHELP","FC2VR_SIGHTS","FC2VR_GPS","FC2VR_NITRO","FC2VR_MODS"};
    return names[size_t(p)];
}
inline constexpr std::array kMenuPages{
    Page::Comfort, Page::Movement, Page::Controls, Page::Bindings, Page::BindingHelp,
    Page::Weapons, Page::Reloading, Page::Sights, Page::Vehicles, Page::Hud, Page::Picture, Page::Gameplay
};
inline constexpr std::array kDirectOptionsPages{Page::GpsAlerts, Page::Nitro, Page::Mods};
constexpr bool DirectOptionsPage(Page page) {
    return page==Page::Root || page==Page::GpsAlerts || page==Page::Nitro || page==Page::Mods;
}
static_assert(kMenuPages.size()+kDirectOptionsPages.size()+1==size_t(Page::Count));
inline const wchar_t* PageTitle(Page p) {
    constexpr const wchar_t* names[]={L"VR Settings",L"Comfort",L"Hands and interaction",L"HUD and notebook",L"Reloading",L"Button mapping",L"Movement",L"Vehicles",L"Weapons and holsters",L"Picture and capture",L"Gameplay modifiers",L"Button guide",L"Sights and scopes",L"Enemy Alert Detection On GPS",L"Nitro Boost",L"Mods"};
    return names[size_t(p)];
}
}
