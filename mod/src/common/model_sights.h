#pragma once
#include "desert_eagle_sight.h"
#include "physical_scope.h"
#include "rifle_reload_rig.h"
#include "special_reload_rig.h"

namespace fc2vr::weapons {
using tracking::Vec3;
struct ModelSight { Vec3 origin,forward,up; };

// LOD0 landmarks, in stock XBG bone coordinates (millimetres).
// Parts on other nodes are at their rest position relative to FRAME. The
// estimates use notch/aperture centres and post tops, not the flash transform.
// Use the root for USAS and M249. Their decoded FRAME animation tracks can
// alias another part, while the root agrees with the stationary geometry.
struct IronLine { uint32_t key; int bone; Vec3 rear,front; };
inline constexpr IronLine ironLines[]={
    {0x003d369c,1,{0,322.6f,142},{0,692.6f,141.9f}},             // ak47
    {0x03c7fc2e,2,{6.4f,199.6f,186.8f},{6.4f,841.6f,187.8f}},   // fn_fal
    {0x4d786da0,3,{168.9f,.2f,170},{723.9f,.2f,173.6f}},         // g3ka4
    {Mp5Key,3,{154,0,197.1f},{520,0,200.5f}},                   // mp5_sd3
    {0x926f7164,2,{-116.9f,-1.4f,142.4f},{-451.9f,-1.4f,139.6f}}, // uzi
    {0x3a634882,2,{-90.6f,0,205.1f},{-270.6f,0,208.3f}},         // mac10
    {0x08c66af9,3,{0,70.4f,153.9f},{0,246.4f,154.8f}},           // 6p9
    {0x4e25cb7b,3,{0,70.4f,153.9f},{0,246.4f,153.7f}},           // makarov
    {0x1caea95c,2,{1.4f,124.6f,136.3f},{1.4f,311.6f,136.7f}},    // star_model_p
    {0x29630135,3,{0,69.7f,121},{0,741.7f,113.3f}},              // ithaca
    {special_reload::SpasHoldKey,4,{419.1f,0,129.7f},{827.1f,0,126.9f}},
    {0xc27eac88,0,{.2f,10,198},{.2f,476,197.1f}},      // usas12
    {0xa08003ca,1,{-16.5f,242.8f,163.6f},{-16.5f,896,166.8f}},      // pkm
    {0x5b699bce,0,{-1,-194.7f,168.1f},{-1,318.3f,168.1f}}                     // m249
};

inline Vec3 SightDirection(const float* frame,Vec3 v) {
    return {v.x*frame[0]+v.y*frame[4]+v.z*frame[8],
            v.x*frame[1]+v.y*frame[5]+v.z*frame[9],
            v.x*frame[2]+v.y*frame[6]+v.z*frame[10]};
}
inline bool SightUnit(Vec3& v) {
    const float length=std::sqrt(tracking::DotProduct(v,v));
    if(!std::isfinite(length) || length<.001f)return false;
    v=tracking::Scale(v,1.f/length);
    return true;
}
inline bool LocalSight(const float* frame,Vec3 origin,Vec3 forward,Vec3 up,ModelSight& out) {
    // Native matrices may carry metadata in column four. Only use XYZ.
    if(!frame)return false;
    float basis[16];
    std::memcpy(basis,frame,sizeof basis);
    basis[3]=basis[7]=basis[11]=0;basis[15]=1;
    if(!SavedDirectionMatrix(basis,1.5f) || model_detail::Determinant(basis)<.99)return false;
    const auto position=tracking::Add(SightDirection(basis,origin),{basis[12],basis[13],basis[14]});
    auto f=SightDirection(basis,forward),u=SightDirection(basis,up);
    // A bind pose, transitional animation or stale rig must not take over.
    if(!SightUnit(f) || f.x<.8f || tracking::DotProduct(position,position)>=1.f)return false;
    u=tracking::Subtract(u,tracking::Scale(f,tracking::DotProduct(u,f)));
    if(!SightUnit(u) || u.z<.7f)return false;
    out={position,f,u};
    return true;
}

// Map both axes together so controller roll and reflected models keep the
// same sight plane. This precedes manual trim and the two-hand rotation.
inline void PlaceSight(float (&rotation)[3][3],const float* de,const float* uw,
                       const float* fw,const float* uc,float handedness) {
    const float sw[3]={de[1]*uw[2]-de[2]*uw[1],de[2]*uw[0]-de[0]*uw[2],de[0]*uw[1]-de[1]*uw[0]};
    const float cw[3]={(fw[1]*uc[2]-fw[2]*uc[1])*handedness,(fw[2]*uc[0]-fw[0]*uc[2])*handedness,
                       (fw[0]*uc[1]-fw[1]*uc[0])*handedness};
    for(int i=0;i<3;++i)for(int k=0;k<3;++k)
        rotation[i][k]=de[i]*fw[k]+uw[i]*uc[k]+sw[i]*cw[k];
}

template<class Bone> bool StockSight(uint32_t key,const Bone* model,int count,ModelSight& out) {
    if(!key || key==0xffffffffu || !model || count<8 || count>18)return false;
    bool matched=PistolRigKey(model,count)==key || RifleReloadRig(model,count).key==key;
    if(!matched && key==0x29630135)matched=IsIthacaRig(model,count);
    if(!matched) {
        const auto* rig=special_reload::Match(model,count);
        using RigKind=special_reload::Kind;
        // Belt animation can change the length-based hold ID. Only
        // canonicalize the local lookup after an exact rig match.
        if(rig && rig->kind==RigKind::Pkm)key=0xa08003ca;
        if(rig && rig->kind==RigKind::M249)key=0x5b699bce;
        matched=rig && ((rig->kind==RigKind::Spas && key==special_reload::SpasHoldKey) ||
            (rig->kind==RigKind::Dart && key==special_reload::DartHoldKey) ||
            rig->kind==RigKind::Pkm || rig->kind==RigKind::M249);
    }
    if(!matched)return false;
    if(key==DesertEagleKey) {
        const Vec3 rear{DesertEagleRear[0],DesertEagleRear[1],DesertEagleRear[2]};
        const Vec3 front{DesertEagleFront[0],DesertEagleFront[1],DesertEagleFront[2]};
        return LocalSight(model[3].model,rear,tracking::Subtract(front,rear),{0,0,1},out);
    }
    for(const auto& line:ironLines) if(line.key==key && line.bone<count
        && (!line.bone || model[line.bone].hash==0x42acfe7d))
        return LocalSight(model[line.bone].model,tracking::Scale(line.rear,.001f),
            tracking::Subtract(line.front,line.rear),{0,0,1},out);
    // Reuse the lens measured for this exact model. Special attachments
    // (crossbow, launchers) retain their own aiming and rendering paths.
    const auto* lens=physical_scope::Find(key);
    return lens && lens->frameBone>=0 && lens->frameBone<count && model[lens->frameBone].hash==lens->frameName
        && LocalSight(model[lens->frameBone].model,lens->center,lens->forward,lens->up,out);
}
} // namespace fc2vr::weapons
