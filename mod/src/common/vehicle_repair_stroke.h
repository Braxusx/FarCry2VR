#pragma once
#include <cstdint>

namespace fc2vr::vehicle_repair {
// A1BU00_StoryMission assigns BrokenCar separately for each opening route.
inline constexpr std::uint64_t TutorialCars[]{
    2056814662525161689ull,2056814710648508635ull,2056814718154215645ull,2056814729290092767ull
};
inline bool TutorialCar(std::uint64_t entity) {
    for (auto id:TutorialCars) if (entity==id) return true;
    return false;
}

struct Point { float x, y, z; };
struct Profile {
    const char* name;
    std::uint32_t root, panels[2];
    int hinge, panel[2];
    Point socket;
    float hoodLength, bumperFromHinge, halfWidth, openReachBelow;
    bool grilleSocket=false;
    constexpr bool ExposedEngine() const {return hinge<0;}
    // Maximum bumper height above the player's feet for the approach assist.
    float maxBumperHeight=grilleSocket?2.41f:socket.z+.43f;
};
// Stock land vehicle XBG hierarchy and hood mesh extents. Socket positions
// are tuned per model to put the handle within reach from the front bumper.
inline constexpr Profile Profiles[]{
    {"Datsun",0xcbf1970a,{0xf29e1c46,0x6b974dfc},1,{2,3},{.12f,1.36f,1.02f},1.02f,1.05f,.81f,.30f},
    {"Jeep Wrangler",0xc76cf367,{0xf29e1c46,0x6b974dfc},19,{20,21},{-.33f,1.77f,1.045f},.96f,1.24f,.86f,.34f},
    {"Jeep Liberty",0xa4afc11f,{0x21f6e169,0xb8ffb0d3},33,{34,35},{-.18f,1.78f,1.19f},1.25f,1.39f,.89f,.36f},
    {"Rover",0x114917f3,{0xf29e1c46,0x6b974dfc},19,{20,21},{.13f,1.97f,1.067f},1.17f,1.57f,.92f,.40f,false,1.72f},
    {"Big truck",0xcf6a073e,{0x6b974dfc,0xf29e1c46},23,{24,25},{.22f,3.33f,1.545f},1.29f,1.70f,1.04f,.67f,true},
};
// The fan boat has a fixed engine, with REPAIRPOINT on the deck ahead of
// EngineSmoke. Place the bit on the reachable forward face of the motor.
inline constexpr Profile FanBoat{"Fan boat",0x3222b9e6,{},-1,{},{.06f,-2.15f,1.25f},0,0,.80f,0,true};
template<class Bone>
inline const Profile* MatchProfile(const Bone* bones,int count) {
    if(!bones || count<3 || count>512 || bones[0].parent!=-1) return nullptr;
    if(bones[0].hash==FanBoat.root) {
        bool wheel=false,throttle=false;
        for(int i=1;i<count;++i) {
            wheel|=bones[i].hash==0x677c1b18;
            throttle|=bones[i].hash==0x2defd4a0;
        }
        return wheel && throttle?&FanBoat:nullptr;
    }
    for(const auto& model:Profiles) {
        if(bones[0].hash!=model.root) continue;
        if(count<=model.panel[1] || bones[model.hinge].hash!=0xc0637c04u || bones[model.hinge].parent!=0) return nullptr;
        for(unsigned i=0;i<2;++i)
            if(bones[model.panel[i]].parent!=model.hinge || bones[model.panel[i]].hash!=model.panels[i]) return nullptr;
        return &model;
    }
    return nullptr;
}
}
