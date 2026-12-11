#pragma once
#include "notebook_model.h"

namespace notebook::setup {
constexpr unsigned Version=1;
constexpr const char* VersionKey="PlayStyleSetupVersion";

enum class Style { Immersive, Classic };
enum class Step { Closed, Style, Handling, Comfort };
enum class Option { Draw, Reload, Jam, Interact, Melee, Position, Turning, Steering, Climb, Sprint, Cinema, Count };
constexpr size_t OptionCount=static_cast<size_t>(Option::Count);

inline constexpr const wchar_t* DrawModes[]={L"Click to cycle",L"Sticky holsters",L"Hold to grab"};
inline constexpr const wchar_t* ReloadModes[]={L"Reload button",L"By hand"};
inline constexpr const wchar_t* JamModes[]={L"Hold reload",L"Tap or shake"};
inline constexpr const wchar_t* InteractModes[]={L"Use button",L"Grip or button"};
inline constexpr const wchar_t* MeleeModes[]={L"Trigger",L"Swing"};
inline constexpr const wchar_t* Positions[]={L"Seated",L"Standing"};
inline constexpr const wchar_t* SteeringModes[]={L"Thumbstick",L"Grip the wheel"};
inline constexpr const wchar_t* ClimbModes[]={L"Ladders only",L"Grab surfaces"};
inline constexpr const wchar_t* SprintModes[]={L"Stick click",L"Arm swing too"};
inline constexpr const wchar_t* SceneModes[]={L"In the world",L"On a panel"};

struct Field {
    Option option;
    Step page;
    Id setting;
    const wchar_t* label;
    const wchar_t* const* labels;
    size_t count;
    unsigned immersive;
    unsigned classic;

    template<size_t N>
    constexpr Field(Option option,Step page,Id setting,const wchar_t* label,
                    const wchar_t* const (&labels)[N],unsigned immersive,unsigned classic)
        : option(option),page(page),setting(setting),label(label),labels(labels),count(N),
          immersive(immersive),classic(classic) {}
};

inline constexpr Field Fields[]={
    {Option::Draw,     Step::Handling,Id::WeaponGrip,    L"Drawing weapons",DrawModes,2,0},
    {Option::Reload,   Step::Handling,Id::PistolReload,  L"Reloading",ReloadModes,1,0},
    {Option::Jam,      Step::Handling,Id::PhysicalUnjam, L"Clearing jams",JamModes,1,0},
    {Option::Interact, Step::Handling,Id::GripInteract,  L"Doors and pickups",InteractModes,1,0},
    {Option::Melee,    Step::Handling,Id::MacheteHits,   L"Machete attacks",MeleeModes,1,0},
    {Option::Position, Step::Comfort, Id::RoomScale,     L"Play position",Positions,1,0},
    {Option::Turning,  Step::Comfort, Id::Turning,       L"Stick turning",kTurningLabels,0,2},
    {Option::Steering, Step::Comfort, Id::MotionSteering,L"Vehicle steering",SteeringModes,1,0},
    {Option::Climb,    Step::Comfort, Id::Climbing,      L"Climbing",ClimbModes,1,0},
    {Option::Sprint,   Step::Comfort, Id::ArmSwingSprint,L"Sprinting",SprintModes,1,0},
    {Option::Cinema,   Step::Comfort, Id::Cinematic,    L"Scripted scenes",SceneModes,0,1},
};
static_assert(std::size(Fields)==OptionCount);

struct Choices {
    Style style=Style::Immersive;
    std::array<unsigned,OptionCount> values{};
    unsigned& operator[](Option option) { return values[static_cast<size_t>(option)]; }
    unsigned operator[](Option option) const { return values[static_cast<size_t>(option)]; }
};

inline Choices Suggested(Style style) {
    Choices result;
    result.style=style;
    for(const auto& field:Fields)
        result[field.option]=style==Style::Immersive ? field.immersive : field.classic;
    return result;
}

inline bool ValidChoices(const Choices& choices) {
    if(choices.style!=Style::Immersive && choices.style!=Style::Classic) return false;
    for(const auto& field:Fields)
        if(choices[field.option]>=field.count) return false;
    return true;
}

using Available=bool (*)(Id);
inline bool FieldAvailable(const Field& field,Available available) {
    if(field.option==Option::Reload)
        return available(Id::PistolReload) || available(Id::RifleReload) || available(Id::ShotgunReload) || available(Id::ManualCrossbowReload);
    if(field.option==Option::Draw) return available(Id::WeaponGrip) && available(Id::HolsterLayout);
    if(field.option==Option::Melee) return available(Id::MacheteHits) && available(Id::MacheteTrigger);
    return available(field.setting);
}

inline Mask SettingsMask(Available available=nullptr) {
    Mask result=Bit(Id::NpcGrab)|Bit(Id::ContactPush)|Bit(Id::TurretMotion)|Bit(Id::ManualRepair);
    for(const auto& field:Fields) {
        if(available && !FieldAvailable(field,available)) continue;
        result|=Bit(field.setting);
        switch(field.option) {
            case Option::Draw: result|=Bit(Id::HolsterLayout)|Bit(Id::PhysicalGrenades)|Bit(Id::ThrowArc); break;
            case Option::Reload:
                result|=Bit(Id::ManualCrossbowReload)|Bit(Id::RifleReload)|Bit(Id::ShotgunReload)|Bit(Id::ManualPump)|Bit(Id::SpasPump);
                break;
            case Option::Melee: result|=Bit(Id::MacheteTrigger); break;
            case Option::Position: result|=Bit(Id::HolsterHipDepth); break;
            default: break;
        }
    }
    if(available) for(const auto& def:kDefinitions)
        if((result&Bit(def.id)) && !available(def.id)) result&=~Bit(def.id);
    return result;
}

inline Values ApplyTo(Values current,const Choices& choices) {
    // Each displayed choice owns its underlying settings on both presets.
    for(const auto& field:Fields) current[field.setting]=static_cast<int>(choices[field.option]);
    const unsigned draw=choices[Option::Draw];
    current[Id::WeaponGrip]=draw==2;
    current[Id::HolsterLayout]=draw!=0;
    current[Id::PhysicalGrenades]=draw!=0; // The chest draw needs the body holster layout.
    current[Id::ThrowArc]=draw==0 ? 0 : (current[Id::ThrowArc]==1 ? 1 : 2);
    current[Id::HolsterHipDepth]=choices[Option::Position]?70:50;
    const bool reload=choices[Option::Reload]!=0;
    current[Id::RifleReload]=current[Id::ShotgunReload]=current[Id::ManualCrossbowReload]=reload;
    current[Id::ManualPump]=current[Id::SpasPump]=reload;
    current[Id::MacheteTrigger]=choices[Option::Melee]==0;
    const bool immersive=choices.style==Style::Immersive;
    current[Id::NpcGrab]=current[Id::ContactPush]=immersive;
    current[Id::TurretMotion]=current[Id::ManualRepair]=immersive;
    return current;
}

inline const wchar_t* ContinueLabel(const Values& current) {
    const auto mask=SettingsMask();
    if(!Changed(current,ApplyTo(current,Suggested(Style::Immersive)),mask))
        return L"Continue with hands-on controls";
    if(!Changed(current,ApplyTo(current,Suggested(Style::Classic)),mask))
        return L"Continue with button controls";
    return L"Continue with my settings";
}

struct Session {
    Step step=Step::Closed;
    Style selected=Style::Immersive;
    std::array<Choices,2> drafts{};
    bool automatic=false;
    bool offered=false;

    bool Start(bool firstRun,unsigned savedVersion) {
        if(step!=Step::Closed || (firstRun && (offered || savedVersion>=Version))) return false;
        automatic=firstRun;
        if(firstRun) offered=true;
        drafts={Suggested(Style::Immersive),Suggested(Style::Classic)};
        step=Step::Style;
        return true;
    }
    void Select(Style style) { selected=style;step=Step::Handling; }
    Choices& Draft() { return drafts[static_cast<size_t>(selected)]; }
    void Close() { step=Step::Closed;automatic=false; }
};
} // namespace notebook::setup
