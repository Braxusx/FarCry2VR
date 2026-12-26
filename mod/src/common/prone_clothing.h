#pragma once
#include <cstdint>

namespace fc2vr::prone {
// Marty's first-person skin mesh. Faces [5373,5427) form an isolated
// neck panel with 37 vertices, none shared with the arms or hands.
constexpr unsigned martySkinIndices=6383*3;
constexpr unsigned panelBegin=5373*3, panelEnd=5427*3;
template<class Draw>
inline void DrawWithoutNeck(unsigned start, int base, Draw draw) {
    draw(panelBegin,start,base);
    draw(martySkinIndices-panelEnd,start+panelEnd,base);
}

// Only attachments on the local pelvis, legs and spine. Held equipment,
// cameras, rig roots, arms and wrists retain their independent visibility.
inline bool StowedPart(bool low,bool local,bool activeWeapon,int bone,int camera){
    return low && local && !activeWeapon && bone>=1 && bone<=13 && bone!=camera;
}
inline bool StowedMap(bool low,bool presented,bool mapControls,bool vehicle){
    return low && !presented && !mapControls && !vehicle;
}
enum class Joint : uint8_t {
    Other, Chest, Collar, Clavicle, RightClavicle, LeftUpperArm,
    LeftUpperTwist, LeftLowerTwist, RightUpperTwist, Pelvis, LeftThigh, RightThigh, Spine, Hand
};

inline Joint ShoulderJoint(uint32_t hash) {
    switch(hash) {
        case 0xb021fd58u: return Joint::Pelvis;
        case 0x04b99707u: return Joint::LeftThigh;
        case 0x33587094u: return Joint::RightThigh;
        case 0x530ec1cbu: return Joint::Spine;
        case 0x43ec5b78u: return Joint::Clavicle;
        case 0x7a8bea23u: return Joint::RightClavicle;
        case 0xd0c75cffu: return Joint::LeftUpperArm;
        case 0x1fb7f041u: return Joint::LeftUpperTwist;
        case 0x57f85f4eu: return Joint::LeftLowerTwist;
        case 0x2839bed0u: return Joint::RightUpperTwist;
        default: return Joint::Other;
    }
}
constexpr unsigned JointBit(Joint j) { return 1u<<unsigned(j); }

enum class Gear { Keep, Holster, VestWithGloves, ScarfWithBandage };
constexpr bool BandageJoint(Joint j) {
    return j==Joint::LeftUpperArm || j==Joint::LeftUpperTwist || j==Joint::LeftLowerTwist;
}
inline Gear ProneGear(const Joint* palette,unsigned size,const uint16_t* indices,unsigned count) {
    unsigned seen=0;
    for(unsigned i=0;i<count;++i) {
        if(indices[i]>=size || palette[indices[i]]==Joint::Other)return Gear::Keep;
        seen|=JointBit(palette[indices[i]]);
    }
    // Marty shares a material between 136 bandage and 286 scarf triangles.
    constexpr unsigned scarf=JointBit(Joint::Chest)|JointBit(Joint::Collar)
        |JointBit(Joint::Clavicle)|JointBit(Joint::RightClavicle)|JointBit(Joint::LeftUpperArm)
        |JointBit(Joint::LeftUpperTwist)|JointBit(Joint::LeftLowerTwist);
    if(seen==scarf) return Gear::ScarfWithBandage;
    constexpr unsigned left=JointBit(Joint::LeftThigh),right=JointBit(Joint::RightThigh);
    constexpr unsigned hips=JointBit(Joint::Pelvis)|left|right;
    constexpr unsigned belt=hips|JointBit(Joint::Spine);
    constexpr unsigned harness=belt|JointBit(Joint::Chest);
    constexpr unsigned straps=harness|JointBit(Joint::Clavicle)|JointBit(Joint::RightClavicle);
    constexpr unsigned sling=JointBit(Joint::Pelvis)|JointBit(Joint::Spine)|JointBit(Joint::Chest)
        |JointBit(Joint::Clavicle)|JointBit(Joint::LeftUpperTwist);
    if(seen==left || seen==right || seen==hips || seen==belt || seen==harness ||
       seen==straps || seen==sling || seen==(sling|left|right)) return Gear::Holster;
    // Marty's vest and glove pieces share a material, but have disjoint triangles.
    constexpr unsigned vest=straps|JointBit(Joint::LeftUpperTwist)
        |JointBit(Joint::RightUpperTwist)|JointBit(Joint::Hand);
    return seen==vest ? Gear::VestWithGloves : Gear::Keep;
}

// Use the current draw's bone indices, not the whole character's palette.
// Clavicles also influence sleeves, so never hide them on their own.
inline bool ClothingOnly(const Joint* palette,unsigned size,const uint16_t* indices,unsigned count) {
    unsigned seen=0;
    for(unsigned i=0;i<count;++i) {
        if(indices[i]>=size) return false;
        const auto joint=palette[indices[i]];
        if(joint==Joint::Other) return false;
        seen|=JointBit(joint);
    }
    // The native palettes repeat the first bone to fill unused slots.
    // Admit shoulder weights only for verified standalone clothing draws.
    constexpr unsigned chest=JointBit(Joint::Chest), neck=JointBit(Joint::Collar);
    constexpr unsigned clavicles=JointBit(Joint::Clavicle)|JointBit(Joint::RightClavicle);
    constexpr unsigned collar=chest|clavicles|JointBit(Joint::LeftUpperTwist)
        |JointBit(Joint::RightUpperTwist); // Paul, 66 faces
    return seen==collar ||
        ((seen&(chest|neck)) && !(seen&~(chest|neck|clavicles)));
}
}
