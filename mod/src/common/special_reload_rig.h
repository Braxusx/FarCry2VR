#pragma once
#include "special_reload.h"
#include "pose_frame.h"
#include "crossbow_attachment.h"
#include "weapon_direction.h"

namespace fc2vr::special_reload {
using tracking::Vec3;

struct Motion {
    int bone=-1;
    Vec3 axis{1,0,0},shift{};
    float angle=0;
};
struct Rig {
    Kind kind=Kind::None;
    const std::uint32_t* bones=nullptr;
    int count=0;
    Motion action{},latch{};
    int ammoBone=-1,seatBone=-1;
    std::uint32_t ammoPose=0,actionPose=0;
    Vec3 sweep{};
    float travel=0,actionReach=0,seatReach=0;
    bool shoulder=false;
};
inline constexpr std::uint32_t SpasBones[]={0x19ad2b68,0xe5733bf3,0x4aebf7f3,0x9bb5f9d3,0x42acfe7d,
    0xd431b68e,0xaf2676da,0xf8365443,0x85bb2cd2};
inline constexpr std::uint32_t DartBones[]={0x887ea070,0x42acfe7d,0x9bb5f9d3,0x85bb2cd2,0xaf2676da,
    0xd431b68e,0xe4488372,0xf1ffce61,0xf8365443};
inline constexpr std::uint32_t PkmBones[]={0x881d5c41,0x42acfe7d,0x9bb5f9d3,0x85bb2cd2,0x7d2c0823,0xaf2676da,
    0xd431b68e,0x049ea792,0x9d0ad9d9,0x04038863,0x7304b8f5,0xed602d56,0x9a671dc0,0x036e4c7a,0x74697cec,0xe4d6617d,0x93d151eb,0xf316d80e};
inline constexpr std::uint32_t SawBones[]={0x8bfa15fd,0x9d0ad9d9,0x04038863,0x7304b8f5,0xed602d56,0x9a671dc0,
    0x036e4c7a,0x74697cec,0xe4d6617d,0x93d151eb,0xf316d80e,0x7d2c0823,0x9bb5f9d3,0x42acfe7d,
    0xd431b68e,0xaf2676da,0x85bb2cd2,0xf8365443};
inline constexpr std::uint32_t MglBones[]={0x814f9731,0x42acfe7d,0xe5733bf3,0xf1ffce61,0xaf2676da,0x9bb5f9d3,
    0xf650c045,0xa306331a,0x3a0f62a0,0xd36cc795,0x4d085236,0xf8365443};
inline constexpr std::uint32_t MortarBones[]={0x4945bae0,0x42acfe7d,0xe8fe98ad,0x86ca15eb,0xaf2676da,0x1f02d526,
    0xf8365443,0xea35212e};
inline constexpr std::uint32_t FlareBones[]={0xb689f8be,0x42acfe7d,0x9bb5f9d3,0xdd96399c,0xe5733bf3,0xaf2676da,0xf8365443};
inline constexpr std::uint32_t FlameBones[]={0xd1347783,0xa908a0b8,0x42acfe7d,0xaf2676da,0xd97141c5,0xe5733bf3,0xf8365443,0xd8d2cba5};
inline constexpr std::uint32_t DartHoldKey=0x8aae16e2;
inline constexpr std::uint32_t SpasHoldKey=0xcddd5bb2;
inline constexpr std::uint32_t FlameHoldKey=0x7b3ffc40;
inline constexpr int FlameNozzleBone=3;
// FX_FIRE in the shipped LPO-50 XBG. Its +Y axis runs along the barrel.
inline constexpr Vec3 FlameNozzleOrigin{-.019137f,.775589f,.115789f};
inline constexpr Vec3 FlameNozzleForward{0,1,0};
inline bool FlameNozzle(const float* model,Vec3& origin,Vec3& forward) {
    if(!weapons::SavedDirectionMatrix(model,1.5f))return false;
    origin={model[12],model[13],model[14]};
    forward={model[4],model[5],model[6]};
    return true;
}

inline constexpr float MortarShellTail=.1176f;
inline constexpr float MortarShellNose=.1105f;
inline bool MortarMouth(Vec3 delta,Vec3 tubeAxis,Vec3 roundAxis,float scale,bool release=false) {
    using namespace tracking;
    const float signedAlignment=DotProduct(tubeAxis,roundAxis);
    if(!std::isfinite(scale) || scale<=0 || !std::isfinite(signedAlignment))return false;
    const bool noseFirst=signedAlignment<0;
    const float endLength=noseFirst?MortarShellNose:MortarShellTail;
    const float alignment=std::fabs(signedAlignment);
    if(noseFirst)roundAxis=Scale(roundAxis,-1.f);
    const auto tip=Subtract(delta,Scale(roundAxis,endLength));
    const float tipDepth=DotProduct(tip,tubeAxis);
    // Clip the leading half of the held prop to the opening.
    const float low=-.18f*scale,high=(release?.105f:.062f)*scale;
    float first=0.f,last=endLength;
    if(alignment>.001f) {
        first=std::max(first,(low-tipDepth)/alignment);
        last=std::min(last,(high-tipDepth)/alignment);
        if(!(first<=last))return false;
    } else if(!(tipDepth>=low && tipDepth<=high))return false;
    const auto radialTip=Subtract(tip,Scale(tubeAxis,tipDepth));
    const auto radialAxis=Subtract(roundAxis,Scale(tubeAxis,alignment));
    const float radialAxisSq=DotProduct(radialAxis,radialAxis);
    const float along=radialAxisSq>.0001f
        ?std::clamp(-DotProduct(radialTip,radialAxis)/radialAxisSq,first,last):last;
    const auto radial=Add(radialTip,Scale(radialAxis,along));
    const float depth=tipDepth+along*alignment;
    const float reach=(.16f-.04f*std::clamp(-depth/(-low),0.f,1.f))*scale;
    return DotProduct(radial,radial)<=reach*reach;
}

inline bool MortarMouthSweep(Vec3 previous,Vec3 delta,Vec3 tubeAxis,Vec3 roundAxis,float scale,bool release) {
    using namespace tracking;
    const auto travel=Subtract(delta,previous);
    const float reach=.36f*scale;
    if(!(DotProduct(travel,travel)<=reach*reach))return false;
    for(float step:{.25f,.5f,.75f})
        if(MortarMouth(Add(previous,Scale(travel,step)),tubeAxis,roundAxis,scale,release))return true;
    return false;
}

// XBG slot indices and MAB motion, measured from the same shipped assets on
// both editions. Sweep and reach are VR contact tolerances in game metres.
inline constexpr Rig Rigs[]={
    {Kind::Spas,SpasBones,9,{1,{1,0,0},{0,-.0879f,0},0},{},2,3,1,2,{0,-1,0},.083f,.145f,.083f},
    {Kind::Dart,DartBones,9,{3,{0,1,0},{0,-.08085f,0},.69422f},{},-1,6,3,4,{0,-.94f,.342f},.080f,.108f,.082f},
    {Kind::Pkm,PkmBones,18,{4,{-1,0,0},{},1.74323f},{},2,2,5,6,{0,.38f,.925f},.067f,.17f,.14f},
    {Kind::M249,SawBones,18,{11,{0,-1,0},{},1.86498f},{},12,12,7,8,{0,.34f,.94f},.067f,.17f,.14f},
    {Kind::Mgl,MglBones,12,{2,{0,1,0},{},1.37949f},{},-1,7,9,10,{-1,0,0},.057f,.16f,.060f},
    {Kind::Mortar,MortarBones,8,{},{},-1,4,11,0,{},0,0,.115f,true},
    {Kind::Flare,FlareBones,7,{2,{-1,0,0},{},1.64f},{4,{1,0,0},{},1.56f},-1,3,12,13,{0,0,-1},.067f,.135f,.083f},
    {Kind::Flame,FlameBones,8,{},{},5,5,14,0,{},0,0,.155f,true},
    {Kind::Crossbow,crossbow_attachment::Hashes,18,{},{},-1,16,3,0,{},0,0,.10f},
};

template<class Bone> const Rig* Match(const Bone* bones,int count) {
    if(!bones)return nullptr;
    for(const auto& rig:Rigs) {
        if(count!=rig.count || bones[0].hash!=rig.bones[0])continue;
        if(rig.kind==Kind::Crossbow)return crossbow_attachment::Model(bones,count)?&rig:nullptr;
        for(int i=0;i<count;++i) {
            const int parent=i==0?-1:rig.kind==Kind::Flare&&i==3?2:
                rig.kind==Kind::Mgl&&i>=6&&i<=10?(i==6?5:6):0;
            if(bones[i].hash!=rig.bones[i] || bones[i].parent!=parent)return nullptr;
        }
        return &rig;
    }
    return nullptr;
}
}
