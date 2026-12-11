#pragma once
#include <cstdint>

namespace fc2vr::launchers {
enum class Rig { None, RPG, Gustaf, M79, MGL };
// Stable shipped-model hold keys. Match complete rigs before animation can
// change the lengths used by the fallback key calculation.
inline constexpr std::uint32_t GustafHoldKey=0xd91a5c9c, MglHoldKey=0x389e8131;
inline bool HasBreech(Rig rig) {return rig==Rig::Gustaf || rig==Rig::M79;}
template<class Bone> Rig Model(const Bone* bones,int count) {
    constexpr std::uint32_t rpg[]={0x2b794a48,0x42acfe7d,0xaf2676da,0x9da4238e,0xe5733bf3,0xf8365443};
    constexpr std::uint32_t gustaf[]={0x47ae62ab,0x42acfe7d,0x85bb2cd2,0x9bb5f9d3,0xaf2676da,0x0aec3bc7,0xf1ffce61};
    constexpr std::uint32_t m79[]={0x4801efbd,0xe5733bf3,0x9bb5f9d3,0x56dfa727,0x42acfe7d,0xaf2676da,0xf8365443};
    constexpr std::uint32_t mgl[]={0x814f9731,0x42acfe7d,0xe5733bf3,0xf1ffce61,0xaf2676da,0x9bb5f9d3,0xf650c045,
        0xa306331a,0x3a0f62a0,0xd36cc795,0x4d085236,0xf8365443};
    if(!bones)return Rig::None;
    const auto match=[&](const auto& ids,Rig rig) {
        if(count!=sizeof(ids)/sizeof(ids[0]))return false;
        for(int i=0;i<count;++i) {
            const int parent=i==0?-1:rig==Rig::M79 && i==3?2:rig==Rig::MGL && i>=6 && i<=10?(i==6?5:6):0;
            if(bones[i].hash!=ids[i] || bones[i].parent!=parent)return false;
        }
        return true;
    };
    if(match(rpg,Rig::RPG))return Rig::RPG;
    if(match(gustaf,Rig::Gustaf))return Rig::Gustaf;
    if(match(m79,Rig::M79))return Rig::M79;
    if(match(mgl,Rig::MGL))return Rig::MGL;
    return Rig::None;
}
inline bool RoundSocket(Rig rig,int bone) {
    switch(rig) {
    case Rig::RPG: return bone==3;
    case Rig::M79: return bone==2 || bone==3;
    case Rig::Gustaf: return bone==3 || bone==5;
    case Rig::MGL: return bone>=7 && bone<=10;
    default: return false;
    }
}
} // namespace fc2vr::launchers
