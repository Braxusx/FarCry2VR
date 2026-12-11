#pragma once
#include <cstdint>
#include <cmath>
namespace fc2vr::weapon_test {
struct TestSpawn {
    const char* name;const char* archetype;
    float halfLength,halfWidth,clearanceHeight=2.2f,standOff=3.5f;
};
// Dealer script dlc1weaponsspawn.lua places this collectible with SpawnEntityFromArchetype.
inline constexpr TestSpawn CrossbowPickup{"Crossbow (DLC)","DLC1Weapons.DLC1.Pickup_Crossbow",.55f,.4f,.65f,1.f};
struct Weapon {const char* name;const char* command;const TestSpawn* pickup=nullptr;};
inline constexpr Weapon Weapons[]={
    {"Makarov","domino_Makarov"},{"Star .45","domino_Star45"},{"Desert Eagle","domino_DesertEagle"},
    {"Silenced 6P9","domino_SilencedMakarov_6P9"},{"Ithaca","domino_Ithaca"},{"SPAS-12","domino_SPAS12"},
    {"USAS-12","domino_USAS12"},{"AK-47","domino_AK47"},{"FN FAL","domino_FNFAL"},
    {"G3-KA4","domino_G3KA4"},{"M16","domino_M16"},{"MP5","domino_MP5"},{"MAC-10","domino_MAC10"},
    {"Uzi","domino_Uzi"},{"M1903","domino_M1903"},{"Dragunov","domino_Dragunov"},{"AS50","domino_AS50"},
    {"Dart rifle","domino_Dart_Rifle"},{"PKM","domino_PKM"},{"M249","domino_M249_Saw"},
    {"RPG-7","domino_RPG7"},{"Carl Gustaf","domino_Carl_Gustaf"},{"M79","domino_M79"},
    {"MGL-140","domino_MGL140"},{"Mortar","domino_Mortar"},{"Flare gun","domino_Flare_Gun"},
    {"Flamethrower","domino_LPO50"},{"IED","domino_IED"},{"Machete","domino_Machete"},
    {CrossbowPickup.name,nullptr,&CrossbowPickup}};
inline constexpr int WeaponCount=sizeof Weapons/sizeof Weapons[0];
inline constexpr TestSpawn Vehicles[]={
    {"Datsun","vehicle.Land.Datsun",2.2f,.95f},
    {"Jeep Wrangler","vehicle.Land.JeepWrangler",2.5f,1.05f},
    {"Jeep Liberty","vehicle.Land.JeepLiberty",2.5f,1.10f},
    {"Rover","vehicle.Land.Rover",3.0f,1.10f},
    {"Big truck","vehicle.Land.BigTruck",4.3f,1.20f,3.1f},
    {"Dune buggy","vehicle.Land.Buggy",2.5f,1.05f},
    {"ATV (DLC)","vehicle.Land.DLC_Vehicle1_DLC1",1.3f,.90f},
    {"Utility truck (DLC)","vehicle.Land.DLC_Vehicle2_DLC1",3.0f,1.40f,4.2f},
};
inline constexpr int VehicleCount=sizeof Vehicles/sizeof Vehicles[0];
inline constexpr int Conditions[]={100,75,50,25,20,10,5};
inline constexpr int ConditionCount=sizeof Conditions/sizeof Conditions[0];
struct MenuInput {
    bool enabled=false,allowed=false,current=false,click=false,give=false,wear=false,close=false;
    float x=0,y=0,trigger=0,leftTrigger=0;
    uint64_t now=0,generation=0;
};
struct MenuEvent {bool opened=false,changed=false,blocked=false;int action=0;}; // 1 give, 2 wear, 3 spawn vehicle
struct Menu {
    bool open=false,drain=false,armed=false,holding=false,needRelease=true;
    bool oldGive=false,oldWear=false,oldClose=false,oldClick=false,vehicles=false;
    int weapon=0,vehicle=0,condition=0,horizontal=0,vertical=0;
    uint64_t started=0,generation=0;
    MenuEvent Step(const MenuInput& i) {
        MenuEvent e;
        const bool neutral=!i.click&&!i.give&&!i.wear&&!i.close&&i.trigger<.2f&&i.leftTrigger<.2f
            &&std::abs(i.x)<.25f&&std::abs(i.y)<.25f;
        if(!i.enabled||!i.allowed||!i.current||generation!=i.generation) {
            // A context loss must not turn menu-held A/X/triggers into gameplay.
            // Keep consuming them until a current, allowed neutral sample returns.
            e.blocked=open||drain;
            generation=i.generation;open=holding=armed=false;drain=e.blocked;needRelease=true;
            horizontal=vertical=0;oldGive=oldWear=oldClose=oldClick=false;return e;
        }
        if(needRelease){e.blocked=drain;if(neutral){needRelease=false;drain=false;}return e;}
        if(drain){e.blocked=true;if(neutral)drain=false;return e;}
        if(!open) {
            if(i.click) {
                if(!holding){holding=true;started=i.now;}
                if(i.now>=started&&i.now-started>=2000) {open=true;armed=false;e.opened=true;e.blocked=true;}
            } else holding=false;
            return e;
        }
        e.blocked=true;
        if(!armed){if(neutral)armed=true;return e;}
        if(i.click&&!oldClick){vehicles=!vehicles;e.changed=true;}
        oldClick=i.click;
        const int x=i.x>.65f?1:i.x<-.65f?-1:0;
        const int y=i.y>.65f?1:i.y<-.65f?-1:0;
        if(!horizontal&&x){
            if(vehicles)vehicle=(vehicle+x+VehicleCount)%VehicleCount;
            else weapon=(weapon+x+WeaponCount)%WeaponCount;
            e.changed=true;
        }
        if(!vehicles&&!vertical&&y){condition=(condition-y+ConditionCount)%ConditionCount;e.changed=true;}
        if(std::abs(i.x)<.25f)horizontal=0;else if(x)horizontal=x;
        if(std::abs(i.y)<.25f)vertical=0;else if(y)vertical=y;
        if(i.close&&!oldClose)open=false;
        else if(i.give&&!oldGive){e.action=vehicles?3:1;open=false;}
        else if(!vehicles&&i.wear&&!oldWear){e.action=2;open=false;}
        oldGive=i.give;oldWear=i.wear;oldClose=i.close;
        if(!open){drain=true;holding=armed=false;horizontal=vertical=0;oldGive=oldWear=oldClose=oldClick=false;}
        return e;
    }
};
}
