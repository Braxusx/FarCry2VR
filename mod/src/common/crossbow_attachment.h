#pragma once
#include <cstdint>
#include "weapon_attachment.h"
#include "weapon_model.h"

namespace fc2vr::crossbow_attachment {
inline constexpr int Count=18,Socket=16;
// Installed DLC crossbow XBG SHA256 44AF025A66AE92F8898953268933DA0DD33153B3A2D17EF4293BD2E1833992CD.
// DLC1's actual generated entity library names Arrow_Shoot_Bone as the bound
// projectile socket. Do not treat it as a manual-reload launcher rig.
// The engine hashes the root name. CRC32("dlc1_crossbow") also reproduces the
// observed native hold key70ad3c10 with the full stock rig and rest lengths.
inline constexpr std::uint32_t Hashes[Count]={0x7314825a,0x743913c9,0x7f134103,0xcb97021c,0xc61af434,
    0x3adf7f05,0x178aebb5,0x165dd894,0xfa7b5d22,0x98502881,0xe19f5848,
    0xf757b4d6,0x8abb154b,0xb384c928,0x39a4f9d6,0x470ee547,0x040c366d,0xaf2676da};
inline constexpr int Parents[Count]={-1,0,0,2,2,0,5,6,7,6,0,10,11,12,11,0,0,0};
// Model-space binds of the animated DLC string and limb nodes (indices 2-15).
// The slack pose offsets the slide and center strand from these authored binds.
struct StringBind {float model[16];float slide;};
inline constexpr StringBind StringBinds[]={
    {{0.f,0.f,1.0000000f,0.f,0.f,1.0000000f,0.f,0.f,-1.0000000f,0.f,0.f,0.f,-0.0559064f,0.0629872f,0.f,1.0000000f},1.f}, // String_Slide
    {{0.9999999f,0.f,0.f,0.f,0.f,1.0000000f,0.f,0.f,0.f,0.f,0.9999999f,0.f,-0.0515839f,0.0304102f,-0.0060076f,1.0000000f},1.f}, // Left_String_Slide_Down
    {{0.9999999f,0.f,0.f,0.f,0.f,1.0000000f,0.f,0.f,0.f,0.f,0.9999999f,0.f,-0.0515839f,0.0304102f,0.0060614f,1.0000000f},1.f}, // Right_String_Slide_Down
    {{0.f,0.f,1.0000000f,0.f,0.f,1.0000000f,0.f,0.f,-1.0000000f,0.f,0.f,0.f,-0.0559064f,0.3720141f,0.0982168f,1.0000000f},0.f}, // Right_UP_Bone
    {{0.f,0.8915070f,-0.4530070f,0.f,-0.0000008f,-0.4530070f,-0.8915069f,0.f,-1.0000000f,0.f,0.0000007f,0.f,-0.0559064f,0.1932653f,0.1890455f,1.0000000f},0.f}, // Right_Down_Bone
    {{-0.0311151f,-0.5855552f,-0.8100351f,0.f,-0.0000005f,-0.8104276f,0.5858388f,0.f,-0.9995158f,0.0182289f,0.0252162f,0.f,-0.0487955f,0.1968070f,0.1851212f,1.0000000f},0.f}, // Pulley_Right
    {{0.0032118f,-0.1844737f,0.9828324f,0.f,0.0033254f,0.9828341f,0.1844631f,0.f,-0.9999893f,0.0026759f,0.0037701f,0.f,-0.0512533f,0.1749587f,0.2106337f,1.0000000f},0.f}, // Right_String_Slide_Up
    {{0.1065677f,0.f,-0.9943053f,0.f,-0.0000010f,0.9999997f,0.f,0.f,0.9943050f,0.0000010f,0.1065677f,0.f,-0.0512039f,0.2196753f,0.1884852f,1.0000000f},0.f}, // Center_String_Right
    {{0.f,0.9999999f,0.f,0.f,0.f,0.f,-0.9999999f,0.f,-0.9999999f,0.f,0.f,0.f,-0.0559064f,0.3720141f,-0.0994537f,1.0000000f},0.f}, // Left_UP_Bone
    {{0.f,0.8890003f,0.4579065f,0.f,0.f,0.4579065f,-0.8890003f,0.f,-0.9999999f,0.f,0.f,0.f,-0.0559065f,0.1936309f,-0.1913353f,1.0000000f},0.f}, // Left_Down_Bone
    {{-0.0310246f,-0.5837617f,0.8113320f,0.f,0.0000010f,0.8117227f,0.5840429f,0.f,-0.9995186f,0.0181205f,-0.0251828f,0.f,-0.0487956f,0.1967852f,-0.1859571f,1.0000000f},0.f}, // Pulley_Left
    {{-0.0031833f,0.1844475f,0.9828371f,0.f,0.0032664f,0.9828388f,-0.1844373f,0.f,-0.9999895f,0.0026232f,-0.0037311f,0.f,-0.0515118f,0.1750713f,-0.2105941f,1.0000000f},0.f}, // Left_String_Slide_Up
    {{0.1077770f,0.f,0.9941750f,0.f,-0.0000008f,0.9999999f,0.f,0.f,-0.9941750f,-0.0000009f,0.1077771f,0.f,-0.0515028f,0.2196754f,-0.1891034f,1.0000000f},0.f}, // Center_String_Left
    {{0.f,0.f,1.0000000f,0.f,0.f,1.0000000f,0.f,0.f,-1.0000000f,0.f,0.f,0.f,-0.0310024f,0.2196753f,0.f,1.0000000f},.5f}, // Center_String
};
template<class Bone> bool Model(const Bone* bones,int count) {
    if(!bones || count!=Count)return false;
    for(int i=0;i<count;++i) {
        if(bones[i].parent!=Parents[i] || bones[i].hash!=Hashes[i])return false;
    }
    return true;
}
template<class Bone> bool ArrowModel(const Bone* bones,int count) {
    // Installed arrow.xbg has one root named "Arrow" (case-sensitive CRC32).
    return bones && count==1 && bones[0].parent==-1 && bones[0].hash==0x19f6c13a;
}
// The held crossbow's shot/reload clips animate its root and temporarily bind
template<class Bone> bool Bore(const Bone* bones,int count,const float* world,float* origin,float* direction) {
    if(!Model(bones,count)||!origin||!direction||!weapons::model_detail::Finite(world)
        || !weapons::model_detail::Finite(bones[1].model)
        || !weapons::model_detail::Finite(bones[Socket].model))return false;
    const float local[3]={-3.3149333e-10f,1.f,9.599997e-7f};
    float axis[3]{},o[3]{},d[3]{};
    for(int j=0;j<3;++j)for(int k=0;k<3;++k)axis[j]+=local[k]*bones[1].model[k*4+j];
    for(int j=0;j<3;++j) {
        o[j]=world[12+j];
        for(int k=0;k<3;++k){o[j]+=bones[Socket].model[12+k]*world[k*4+j];d[j]+=axis[k]*world[k*4+j];}
        if(!std::isfinite(o[j])||!std::isfinite(d[j]))return false;
    }
    const float length=std::sqrt(d[0]*d[0]+d[1]*d[1]+d[2]*d[2]);
    if(!std::isfinite(length)||length<1e-6f)return false;
    for(int j=0;j<3;++j){origin[j]=o[j];direction[j]=d[j]/length;}return true;
}
// The held crossbow's shot/reload clips animate its root and temporarily bind
// it to Spine2. Keep only the rigid gun anchored; preserve relative part motion.
template<class Bone> bool AnchorHeld(const weapons::AttachmentOwner& saved,
        const weapons::AttachmentOwner& current,std::uint64_t now,std::uint64_t published,
        bool enabled,bool held,int& bone,std::uint32_t parentBoneHash,float* offset,
        const float* restOffset,Bone* bones,int count,const float* restRoot) {
    if(!enabled || !held || !weapons::SameAttachment(saved,current)
        || now<published || now-published>250 || !Model(bones,count)
        || (bone!=current.hand && bone!=current.camera && parentBoneHash!=0x1630abf4u)
        || !offset || !weapons::model_detail::Finite(offset)
        || !weapons::model_detail::Finite(restOffset)) return false;
    if(!weapons::AnchorModelRoot(bones,count,restRoot))return false;
    bone=current.hand;
    std::memcpy(offset,restOffset,16*sizeof(float));
    return true;
}
}
