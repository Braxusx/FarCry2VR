#pragma once
#include <cstdint>
#include <initializer_list>
#include <string>
#include "gameplay_bindings.h"
#include "dunia_name.h"

namespace fc2vr::tutorial {

// Field-note IDs are persisted in the player's Shown mask. New lessons append at the end.
enum class Lesson : uint8_t {
    None, Map, Holsters, AmmoPouch, Magazine, Pump, Shells, Spas, Breech, Rocket,
    Dart, Belt, Revolver, Flare, Fuel, Mortar, Jam, Grenade, Steering, Boat,
    Turret, Repair, Swim, Sprint, Climb, Flashlight, Machete, Support, Gustaf, Swap, Ied, ButtonReload, ButtonJam, ButtonMortar,
    GripInteract, DriverSidearm, Crossbow, VehicleRadio, RadioLibrary, Count
};

struct Settings {
    gameplay_bindings::Bindings bindings=gameplay_bindings::Defaults();
    bool hold=true, separate=true, physicalGrenades=true, arc=true, scopeGrip=true;
    bool manualPistol=false, steering=false, handbrakeA=false, turret=true, repair=false, armSprint=false;
    bool physicalJam=false,gripUse=false, chargingTrigger=false, monocular=true,mapStatus=true,machete=true;
    bool iedHandAim=true,steamVr=false,driver=false,radioDashboard=true;
    bool frameLeft=false, frameRight=false, indexLeft=false;
    Lesson reload=Lesson::None;
};

using dunia::Crc;
inline constexpr uint32_t Section=Crc("Tutorial");

inline const wchar_t* Button(const Settings& s,gameplay_bindings::Action action) {
    using gameplay_bindings::Input;
    switch(s.bindings[action]) {
        case Input::LeftX: return s.frameLeft?L"D-pad down":s.indexLeft?L"left A":L"X";
        case Input::LeftY: return s.frameLeft?L"D-pad up":s.indexLeft?L"left B":L"Y";
        case Input::RightA: return L"A";
        case Input::RightB: return L"B";
        case Input::LeftTrigger: return L"the left trigger";
        case Input::RightStickUp: return L"right-stick up";
        case Input::RightStickDown: return L"right-stick down";
        case Input::RightStickClick: return L"the right stick click";
        case Input::LeftStickClick: return L"the left stick click";
        case Input::DpadLeft: return L"D-pad left";
        case Input::DpadRight: return L"D-pad right";
        case Input::RightX: return L"right X";
        case Input::RightY: return L"right Y";
        case Input::LeftBumper: return L"the left bumper";
        case Input::RightBumper: return L"the right bumper";
        case Input::View: return L"View";
        default: return nullptr;
    }
}
inline std::wstring WithButton(const Settings& s, gameplay_bindings::Action action,
                               const wchar_t* verb,const wchar_t* suffix,const wchar_t* name) {
    if(const auto* button=Button(s,action)) return std::wstring(verb)+button+suffix;
    return std::wstring(L"Assign ")+name+L" in VR Settings > Button mapping.";
}

// The driver has fixed map controls. On foot the same actions follow the
// player's bindings, including during a walking briefing.
inline std::wstring MapControl(const Settings& s,gameplay_bindings::Action action,const wchar_t* suffix) {
    using A=gameplay_bindings::Action;
    if(s.driver) return std::wstring(action==A::Map?L"Press Y":L"Press B")+suffix;
    return WithButton(s,action,L"Press ",suffix,action==A::Map?L"Map":L"Reload");
}

inline std::wstring SwapConsequence(uint32_t category,bool occupied,const wchar_t* outgoing) {
    const wchar_t* slot=category==Crc("primary")?L"primary slot":category==Crc("secondary")?L"secondary slot":
        category==Crc("special")?L"special slot":category==Crc("melee")?L"melee slot":L"weapon slot";
    if(!occupied) return std::wstring(L"Fills your empty ")+slot+L".";
    if(!outgoing) return std::wstring(L"Replaces the weapon in your ")+slot+L".";
    return std::wstring(L"Replaces ")+outgoing+L" in your "+slot+L".";
}

inline std::wstring HandedText(std::wstring text,bool leftHanded) {
    if(!leftHanded) return text;
    constexpr const wchar_t* anatomy[]={L" hand",L" grip",L" trigger",L" shoulder",L" hip",L" chest",L" temple",L" wrist",L" arm"};
    for(size_t pos=0;pos<text.size();++pos) {
        if(pos && ((text[pos-1]>=L'a' && text[pos-1]<=L'z') || (text[pos-1]>=L'A' && text[pos-1]<=L'Z')))continue;
        const bool upper=text[pos]==L'L' || text[pos]==L'R';
        const bool right=text.compare(pos,5,upper?L"Right":L"right")==0;
        if(!right && text.compare(pos,4,upper?L"Left":L"left")!=0)continue;
        const size_t length=right?5:4;
        for(const auto part:anatomy) if(text.compare(pos+length,std::char_traits<wchar_t>::length(part),part)==0) {
            text.replace(pos,length,right?(upper?L"Left":L"left"):(upper?L"Right":L"right"));
            break;
        }
    }
    return text;
}
inline std::wstring SwapInstructions(const Settings& s) {
    using A=gameplay_bindings::Action;
    const auto* button=Button(s,A::WeaponCycle);
    if(!button) return L"Assign Cycle / swap weapon in VR Settings > Button mapping.";
    std::wstring text;
    if(s.bindings[A::WeaponCycle]==gameplay_bindings::Input::RightStickClick)
        text=L"Point your right hand or gun at a loose weapon. Click and hold the right stick to take it.";
    else
        text=std::wstring(L"Point your right hand or gun at a loose weapon. Hold ")+button+L" to take it.";
    if(!s.hold) text+=L" A tap cycles your drawn weapon.";
    return text;
}
inline std::wstring HolsterInstructions(const Settings& s) {
    using A=gameplay_bindings::Action;
    std::wstring text;
    if(s.separate && s.hold)
        text=L"Reach to a shoulder or hip with your right hand. Hold the grip to draw. Release to stow. Prefer Sticky grip or Classic cycling?";
    else if(s.separate)
        text=L"Sticky grip: squeeze at a shoulder or hip to draw. Release and the weapon stays in hand. To stow, hold your free left grip and click the right stick.";
    else {
        text=s.hold?L"Hold the right grip at a holster to draw. Keep it squeezed. ":L"Classic cycling: ";
        text+=WithButton(s,A::WeaponCycle,L"Tap ",L" to cycle your weapons.",L"Cycle / swap weapon");
    }
    return text+L" Change grip or holster layout in VR Settings > Weapons and holsters.";
}

inline std::wstring NativeText(uint32_t key,const Settings& s) {
    using A=gameplay_bindings::Action;
    auto bind=[&](A action,const wchar_t* suffix,const wchar_t* name) {
        return WithButton(s,action,L"Press ",suffix,name);
    };
    auto holster=[&](const wchar_t* position) -> std::wstring {
        if(!s.separate) return (s.hold?std::wstring(L"Keep the right grip on a drawn weapon. "):std::wstring{})+WithButton(s,A::WeaponCycle,L"Tap ",L" to cycle weapons.",L"Cycle / swap weapon");
        return std::wstring(L"Squeeze the right grip at ")+position+(s.hold?L" and keep it held.":L" to draw.");
    };
    const wchar_t* tag=L" Aim at the point of interest and press the right trigger when the ring turns green.";
    const wchar_t* mono=L"With the map open, squeeze the right grip in front of you and raise the monocular to your eye.";
    switch(key) {
        case Crc("TU01_MESSAGE"): case Crc("TU01_MESSAGE_WIN32"): return L"Turn your head to look around.";
        case Crc("TU02_MESSAGE"): case Crc("TU02_MESSAGE_WIN32"): return L"Move with the left stick and turn with the right stick.";
        case Crc("TU03_MESSAGE"): case Crc("TU03_MESSAGE_WIN32"):
        case Crc("TU03_MESSAGE_XENON"): case Crc("TU03_MESSAGE_PS3"):
            return std::wstring(s.scopeGrip?L"Grip the foregrip and raise the sights to your eye. ":L"Raise the sights to your eye. ")
                +L"Use the right trigger to fire. "+(s.reload==Lesson::Magazine?bind(A::Reload,L" to eject the magazine.",L"Reload")
                    :s.reload==Lesson::ButtonReload?bind(A::Reload,L" to reload.",L"Reload"):L"Follow this weapon's reload field note.");
        case Crc("TU04_MESSAGE"):
            return HolsterInstructions(s);
        case Crc("TU05_MESSAGE"): return bind(A::Jump,L" to jump.",L"Jump");
        case Crc("TU06_MESSAGE"): return bind(A::Crouch,L" to toggle crouch.",L"Crouch");
        case Crc("TU07_MESSAGE"): case Crc("TU07_MESSAGE_PS3"): case Crc("TU15_MESSAGE"):
        case Crc("TU15_MESSAGE_PS3"): return bind(A::Map,L" to answer a ringing phone.",L"Map");
        case Crc("TU08_MESSAGE"): case Crc("TU08_MESSAGE_PS3"):
        case Crc("TU11_MESSAGE"): case Crc("TU11_MESSAGE_PS3"): {
            const bool firstCar=key==Crc("TU11_MESSAGE") || key==Crc("TU11_MESSAGE_PS3");
            return std::wstring(s.frameRight?L"Press Menu on your right controller":
                    s.steamVr?(s.indexLeft?L"Press both A buttons together":L"Press A and X together"):L"Press Menu on your left controller")
                +L" for your objectives on the first notebook page. Press B to resume."
                +(firstCar?L" Finish the map lesson before driving.":L"");
        }
        case Crc("TU09_MESSAGE"): return MapControl(s,A::Reload,L" to cycle map scales. Keep going until the game asks you to put the map away.");
        case Crc("TU10_MESSAGE"): case Crc("TU51_MESSAGE"):
            return s.gripUse?L"Face the object, reach toward it with either empty hand and squeeze that grip."
                :bind(A::Use,L" when you are close to the object.",L"Use");
        case Crc("TU12_MESSAGE"): case Crc("TU12_MESSAGE_WIN32"):
        case Crc("TU12_MESSAGE_XENON"): case Crc("TU12_MESSAGE_PS3"):
            return std::wstring(s.steering?L"Grip the steering controls or use a thumbstick. Both are available while driving. ":L"Steer with the stick. ")
                +L"Right trigger accelerates. Left trigger brakes or reverses. Press X to exit.";
        case Crc("TU13_MESSAGE"): case Crc("TU13_MESSAGE_PS3"): case Crc("TU37_MESSAGE"):
            return MapControl(s,A::Map,L" to take out your paper map and GPS.");
        case Crc("TU14_MESSAGE"):
            return L"A local map is available near key locations. "+MapControl(s,A::Reload,L" with the map open to change scale.");
        case Crc("TU16_MESSAGE"):
            if(const auto* use=Button(s,A::Use)) return SwapInstructions(s)+L" With empty hands, look at the gun and press "+use+L" to pick it up.";
            return SwapInstructions(s);
        case Crc("TU17_MESSAGE"): case Crc("TU17_MESSAGE_XENON"):
        case Crc("TU20_MESSAGE"): case Crc("TU20_MESSAGE_XENON"):
            return s.monocular?std::wstring(mono)+tag:std::wstring{};
        case Crc("TU18_MESSAGE"): case Crc("TU18_MESSAGE_XENON"):
            return s.monocular?std::wstring(L"Aim at a health station, vehicle, mounted weapon or ammo pile.")+tag:std::wstring{};
        case Crc("TU19_MESSAGE"): case Crc("TU19_MESSAGE_XENON"):
            if(!s.monocular) return {};
            return s.hold?L"Release the right grip to put the monocular away and see the detailed map."
                :L"Squeeze the right grip again to put the monocular away and see the detailed map.";
        case Crc("TU21_MESSAGE"): return holster(L"your right shoulder");
        case Crc("TU22_MESSAGE"): return holster(L"your right hip");
        case Crc("TU23_MESSAGE"): return holster(L"your left shoulder");
        case Crc("TU24_MESSAGE"): {
            const std::wstring repair=s.repair?L"Grip and lift the hood, then work the ratchet on the engine."
                :bind(A::Use,L" near the engine to repair it.",L"Use");
            return repair+L" The first car unlocks after the map lesson and phone call.";
        }
        case Crc("TU26_MESSAGE"): return bind(A::Use,L" near the medkit to pick up syrettes.",L"Use");
        case Crc("TU28_MESSAGE"): case Crc("TU28_MESSAGE_WIN32"):
            return std::wstring(s.handbrakeA?L"Click the left stick to change seats. Hold A for the handbrake. "
                :s.steering?L"Press A to change seats. Click the left stick for the handbrake. "
                :L"Press A to change seats. Squeeze the left grip for the handbrake. ")
                +L"Turn your head to look around. Press Y for the map.";
        case Crc("TU29_MESSAGE"): case Crc("TU29_MESSAGE_WIN32"): case Crc("TU29_MESSAGE_PS3"):
            return bind(A::Map,L" to open the map and use the diamond tracker.",L"Map");
        case Crc("TU31_MESSAGE"): return bind(A::Heal,L" to take your malaria medicine.",L"Heal");
        case Crc("TU33_MESSAGE"): case Crc("TU33_MESSAGE_WIN32"):
            return WithButton(s,A::Sprint,s.armSprint?L"Push forward and swing your arms, or press ":L"Push forward and press ",L" to sprint.",L"Sprint");
        case Crc("TU34_MESSAGE"):
            return s.separate?L"Right grip at your left hip draws the machete. Your right shoulder holds the primary weapon."
                :holster(L"");
        case Crc("TU35_MESSAGE"):
            return s.separate?L"Right grip at your right hip draws the secondary. Your left shoulder holds the special weapon."
                :holster(L"");
        case Crc("TU38_MESSAGE"): case Crc("TU53_MESSAGE"): case Crc("TUTORIAL_HEAL_TEXT_1"):
            return bind(A::Heal,L" to use a syrette when wounded.",L"Heal");
        case Crc("TUTORIAL_CRITICAL_TEXT_2"): return bind(A::Heal,L" to stabilize your health.",L"Heal");
        case Crc("TU39_MESSAGE"): return L"Move the left stick sideways to change the time on the watch. Press A to confirm.";
        case Crc("TU40_MESSAGE"): return bind(A::Use,L" near the blue case on the shelf to save.",L"Use");
        case Crc("TU41_MESSAGE"): case Crc("TU41_MESSAGE_PS3"): return MapControl(s,A::Map,L" again to put the paper map away.");
        case Crc("TU44_MESSAGE"): case Crc("TU56_MESSAGE"):
            if(s.physicalGrenades && s.separate) return L"Grip a grenade or Molotov at your left chest with a free hand. Swing and release to throw.";
            if(s.arc && s.bindings[A::Grenade]==gameplay_bindings::Input::LeftTrigger)
                return L"Hold the left grip and pull the left trigger to aim the throw. Release to throw.";
            return bind(A::Grenade,L" to throw the selected grenade or Molotov.",L"Grenade");
        case Crc("TU52_MESSAGE"): case Crc("TUTORIAL_WEAPON_RELIABILITY_4"):
            if(s.physicalJam) return L"Tap the jammed gun firmly with your open support hand, or grip it with both hands and shake. Repeat until it clears.";
            return WithButton(s,A::Reload,L"Hold ",L" to clear the jam.",L"Reload");
        case Crc("TU54_MESSAGE"):
            return WithButton(s,A::Heal,L"Hold ",L" to switch between grenades and Molotovs.",L"Heal");
        case Crc("TUTORIAL_BUDDY_DOWN_1"):
            return L"Your buddy is critically wounded. Use the right trigger to heal with a syrette. Press A to switch to the sidearm.";
        case Crc("TUTORIAL_BUDDY_DOWN_2"):
            return L"If you cannot heal your buddy, finish with the sidearm or press X to leave.";
        case Crc("TUTORIAL_BUDDY_DOWN_BANNER"): case Crc("TU77_MESSAGE"):
            return L"Right trigger to act. A switches sidearm or syrette. X leaves.";
        case Crc("TUTORIAL_WEAPON_SIGNAL_MACHETE"): return s.separate?L"Left hip":holster(L"");
        case Crc("TUTORIAL_WEAPON_SIGNAL_PRIMARY"): return s.separate?L"Right shoulder":holster(L"");
        case Crc("TUTORIAL_WEAPON_SIGNAL_SECONDARY"): return s.separate?L"Right hip":holster(L"");
        case Crc("TUTORIAL_WEAPON_SIGNAL_SPECIAL"): return s.separate?L"Left shoulder":holster(L"");
        default: return {};
    }
}

inline Lesson ReloadFieldNote(Lesson sampled,bool weaponVisible,bool holsterHelpReady,
                              bool mortarControls,bool manualMortar) {
    if(!weaponVisible) return Lesson::None;
    if(mortarControls) return manualMortar?Lesson::Mortar:Lesson::ButtonMortar;
    if(sampled==Lesson::Mortar || sampled==Lesson::ButtonMortar) return Lesson::None;
    if(sampled==Lesson::Jam || sampled==Lesson::ButtonJam || holsterHelpReady) return sampled;
    return Lesson::None;
}

struct Card { const wchar_t* title=nullptr; std::wstring text; };
inline Card Instructions(Lesson lesson,const Settings& s) {
    switch(lesson) {
        case Lesson::Map: return {L"Map and GPS", MapControl(s,gameplay_bindings::Action::Reload,L" to change map scale.")
            +(s.monocular?L" Grip in front with your right hand and lift to your eye to scout.":L"")
            +(s.mapStatus?L" Your map displays are along its lower edge.":L"")};
        case Lesson::Holsters: return {L"Draw and stow",HolsterInstructions(s)};
        case Lesson::GripInteract: return {L"Doors and objects",
            L"Face a door or usable object and move within reach. Squeeze the grip on either empty hand to use it."};
        case Lesson::ButtonReload: return {L"Reload",WithButton(s,gameplay_bindings::Action::Reload,L"Press ",L" to reload this weapon.",L"Reload")};
        case Lesson::ButtonJam: return {L"Clear a jam",WithButton(s,gameplay_bindings::Action::Reload,L"Hold ",L" to clear the jam.",L"Reload")};
        case Lesson::AmmoPouch: return {L"Ammo pouch", L"Reach to your vest with your support hand and grip fresh ammo. Hold its grip and trigger together to move the pouch."};
        case Lesson::Magazine: return {L"Magazine reload",
            WithButton(s,gameplay_bindings::Action::Reload,L"Press ",L" to eject the magazine.",L"Reload")
            +L" Seat a fresh mag from your vest. If you ran dry, "
            +(s.chargingTrigger?L"hold the left trigger at the slide or bolt and cycle it."
                :L"grip and cycle the slide or bolt.")};
        case Lesson::Pump: return {L"Ithaca reload", L"Take a shell from your vest and push it into the loading port. Grip the fore-end and work it back and forward to chamber a round."};
        case Lesson::Shells: return {L"Shotgun reload", L"Take a shell from your vest and push it into the loading port. Repeat for each shell you need."};
        case Lesson::Spas: return {L"SPAS-12 reload", L"Load shells from your vest into the loading port. Work the fore-end after loading from empty. The SPAS pump setting controls cycling between shots."};
        case Lesson::Breech: return {L"M79 reload", L"Grip the barrel near the latch and swing it open. Seat a round from your vest. Grip the barrel, swing it shut and release."};
        case Lesson::Rocket: return {L"RPG-7 reload", L"Grip a rocket from behind your left shoulder. Hold the grip and bring the rocket to the front socket until it seats."};
        case Lesson::Gustaf: return {L"Carl Gustaf reload", L"Open the rear breech. Grip a round from behind your left shoulder, seat it in the rear and close the breech."};
        case Lesson::Dart: return {L"Dart rifle reload", L"Open the action. Grip a dart from your vest and seat it in the rifle. Close the action before firing."};
        case Lesson::Belt: return {L"Belt-fed reload", L"Lift the cover and remove the old box. Seat a fresh box from your vest. Place its belt on the feed tray, then close the cover."};
        case Lesson::Revolver: return {L"MGL-140 reload", L"Open the launcher and grab rounds from your vest. Seat them in the cylinder and close the launcher."};
        case Lesson::Flare: return {L"Flare gun reload", L"Open the breech and insert a fresh flare from your vest. Close the breech."};
        case Lesson::Crossbow: return {L"Crossbow reload", L"Take a bolt from your ammo pouch with the left grip. Keep holding it, bring it to the front of the rail, then pull it back until it seats."};
        case Lesson::Fuel: return {L"Flamethrower reload", L"Grip a fresh tank from behind your left shoulder and seat it on the weapon."};
        case Lesson::Mortar: {
            using A=gameplay_bindings::Action;
            const auto* map=Button(s,A::Map);
            const auto* reload=Button(s,A::Reload);
            std::wstring text=L"Crouch and plant with right grip held. Grab a shell behind your left shoulder. ";
            if(map || reload) {
                text+=L"Press ";text+=map?map:reload;
                if(map && reload) {text+=L" or ";text+=reload;}
                text+=L" to change it. ";
            } else text+=L"Assign Map or Reload in Button mapping to change shells. ";
            return {L"Mortar",text+L"Aim with the right stick. Release the shell at the tube to fire."};
        }
        case Lesson::ButtonMortar: {
            using namespace gameplay_bindings;
            const auto change=s.bindings[Action::Reload]==Input::LeftTrigger
                ?std::wstring(L"Assign Reload to another button to switch shells while planted.")
                :WithButton(s,Action::Reload,L"Press ",L" to load or switch shells.",L"Reload");
            return {L"Mortar controls",L"Hold the left trigger to plant. "+change
                +L" Fire with the right trigger. Release the left trigger to pick up the mortar."};
        }
        case Lesson::Swap: return {L"Swap weapons",SwapInstructions(s)};
        case Lesson::Ied: return {L"IED and remote",
            std::wstring(L"The IED replaces your sidearm at the right hip. ")+(s.iedHandAim?L"Aim with your right hand. ":L"Look toward your target. ")
            +(s.iedHandAim?L"Touch a surface with the charge and press the right trigger to attach it. Press in open space to toss it. ":L"Right trigger places the charge on a nearby surface or tosses it. ")
            +L"Left trigger switches items. With the remote, right trigger detonates."};
        case Lesson::Jam: return {L"Clear a jam", L"Tap the gun firmly with your open support hand, or hold it with both hands and shake. Repeat until it clears."};
        case Lesson::Grenade: return {L"Physical throw", L"Grip the item at your left chest. The count follows the holding wrist. Swing and release to throw, or release back at the chest to put it away."};
        case Lesson::Steering: if(!s.steering) return {L"Driving",NativeText(Crc("TU12_MESSAGE"),s)};
            return {L"Motion steering", L"Grab the rim with either hand and keep the grip held to steer. The thumbstick also steers, even while gripping. Right trigger accelerates. Left trigger brakes or reverses."};
        case Lesson::DriverSidearm:
            return {L"Driver sidearm",std::wstring(s.steering ? L"Steer with your left hand on the wheel. " : L"Steer with the left stick. ")
                +L"Hold right grip at your hip to draw. Release the gas, then pull to fire. "
                +(s.manualPistol ? L"B ejects a pistol mag. Use your left hand to reload. " : L"B reloads. ")
                +L"Brake to end speed hold. Release right grip to holster."};
        case Lesson::VehicleRadio:
            return {L"Vehicle radio", std::wstring(L"Flick the right stick straight down twice for power. Hold it up for the next track or down for the previous track.")
                +(s.radioDashboard ? L" If you see controls beside the GPS, touch them with a free thumb." : L"")};
        case Lesson::RadioLibrary:
            return {L"Bring your own music", L"Put your music files in the game's bin\\Radio folder, then restart the game. MP3, FLAC and WAV all work."};
        case Lesson::Boat: if(!s.steering) return {L"Boat steering",L"Use the thumbstick to steer. Right trigger accelerates. Left trigger brakes or reverses."};
            return {L"Boat steering", L"Hold left grip. Push forward to turn left or pull back to turn right. Release to let go. The right lever and thumbstick also steer. Use the left primary button to exit."};
        case Lesson::Turret: return {L"Mounted gun", L"Hold the handles to aim. Move your hands sideways to turn, and fire with the right trigger. Squeeze both grips, then release both to leave."};
        case Lesson::Repair: return {L"Manual vehicle repair", L"Open the hood if there is one. Seat the ratchet, release and grip the handle again. Swing sideways and back. Pull the tool clear when done."};
        case Lesson::Swim: return {L"Motion swimming", L"Reach forward and pull the water back with your hands. The left stick still moves you while swimming."};
        case Lesson::Sprint: return {L"Arm-swing sprint", L"Push the left stick forward and swing your arms. Stop swinging to return to a walk while holding the stick forward."};
        case Lesson::Climb: return {L"Climbing", L"Reach to a ledge, squeeze a grip, and pull yourself up. Move the free hand to another hold before releasing the first."};
        case Lesson::Flashlight: return {L"Flashlight", L"Raise your left hand to your left temple and squeeze its trigger to toggle the light."};
        case Lesson::Machete: return {L"Machete", L"Swing the tracked hand to strike with the blade."};
        case Lesson::Support: return {L"Support grip and sights", L"Grip the foregrip with your left hand to steady the weapon. Raise the sights to your eye. Release the support grip to lower the scope."};
        default: return {};
    }
}

// Native menus and campaign notices can disappear a few frames before the
// next script instruction arrives. Introductions need uninterrupted reading
// time. Action-specific notes (such as a jam or swap) keep their immediate use.
struct IntroTiming {
    static constexpr double QuietMs=2200,ReadableMs=2500;
    double resumeAt=0,visibleSince=0,lastFrame=-1;
    Lesson visible=Lesson::None;
    void Frame(double now,bool interrupted) {
        // A flat native page can stop submitting the gameplay HUD altogether.
        if(interrupted || lastFrame<0 || now-lastFrame>500) {
            resumeAt=now+QuietMs;
            visible=Lesson::None;
        }
        lastFrame=now;
    }
    bool Ready(double now) const {return now>=resumeAt;}
    bool Readable(Lesson lesson,double now) {
        if(visible!=lesson) {visible=lesson;visibleSince=now;}
        if(lesson==Lesson::None) return false;
        if(lesson==Lesson::GripInteract || lesson==Lesson::Map || lesson==Lesson::Holsters || lesson==Lesson::DriverSidearm
            || lesson==Lesson::VehicleRadio || lesson==Lesson::RadioLibrary)
            return now-visibleSince>=ReadableMs;
        return true;
    }
};

// IDs are stored in the player's INI. Append new lessons before Count.
struct Session {
    static constexpr double DisplayMs=8000, GapMs=4000;
    uint64_t shown=0;
    Lesson active=Lesson::None;
    double until=0,next=0;

    bool Seen(Lesson lesson) const {return (shown & (uint64_t(1)<<unsigned(lesson)))!=0;}
    Lesson RadioFieldNote(int tracks) const {
        if(tracks>0) return Lesson::VehicleRadio;
        if(tracks==0 && !Seen(Lesson::VehicleRadio)) return Lesson::RadioLibrary;
        return Lesson::None;
    }
    bool Presented(Lesson lesson) {
        if(lesson==Lesson::None || lesson!=active || Seen(lesson)) return false;
        shown|=uint64_t(1)<<unsigned(lesson);
        return true;
    }
    Lesson Update(double now,bool ready,std::initializer_list<Lesson> eligible) {
        auto offered=[&](Lesson lesson) {
            for(auto item:eligible) if(item==lesson) return true;
            return false;
        };
        if(active!=Lesson::None && (!ready || now>=until || !offered(active))) {
            if(Seen(active)) next=now+GapMs;
            active=Lesson::None;
        }
        if(!ready) return Lesson::None;
        // Contextual help can interrupt a general introduction while the player can act.
        for(auto lesson:{Lesson::Jam,Lesson::ButtonJam,Lesson::Swap,Lesson::GripInteract}) {
            if(!offered(lesson)) continue;
            if(active==lesson) return active;
            if(!Seen(lesson)) {active=lesson;until=now+DisplayMs;return active;}
        }
        if(active!=Lesson::None || now<next) return active;
        for(auto lesson:eligible) if(lesson!=Lesson::None && !Seen(lesson)) {
            active=lesson;until=now+(lesson==Lesson::DriverSidearm ? 12000 : DisplayMs);break;
        }
        return active;
    }
};
static_assert(unsigned(Lesson::Count)<64);

} // namespace fc2vr::tutorial
