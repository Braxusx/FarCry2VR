#pragma once
#include "pistol_reload_rig.h"
#include "weapon_model.h"

namespace fc2vr::weapons {
inline constexpr std::uint32_t DesertEagleKey=0x2fa6d47e;
// deserteagle.xbg SHA256 57BD2138AC07D0F97EF52EBADB61ABCFDEFF7D618BAD24F95161CBD2FDF40B07.
// Rear-notch top centre and front-post top centre, expressed in FRAME (bone 3).
// The native camera/hip animation is not this line. Freeze the rear notch in
// its in-battery location so slide recoil/reloading cannot steer a later shot.
inline constexpr float DesertEagleRear[3]={.0001830813f,.097206688f,.12810048f};
inline constexpr float DesertEagleFront[3]={-.0000152592f,.32932461f,.13022247f};

template<class Bone> bool DesertEagleSight(const Bone* bones,int count,const float* world,
        float* origin,float* direction,float* up) {
    if(PistolRigKey(bones,count)!=DesertEagleKey || !origin || !direction || !up
        || !model_detail::Finite(world) || !model_detail::Finite(bones[3].model))return false;
    const auto* frame=bones[3].model;
    if(std::fabs(model_detail::Determinant(frame))<1e-8
        || std::fabs(model_detail::Determinant(world))<1e-8)return false;
    float rear[3]{},front[3]{},top[3]{},o[3]{},d[3]{},u[3]{};
    for(int j=0;j<3;++j) {
        rear[j]=front[j]=frame[12+j];top[j]=frame[8+j];
        for(int k=0;k<3;++k) {
            rear[j]+=DesertEagleRear[k]*frame[k*4+j];
            front[j]+=DesertEagleFront[k]*frame[k*4+j];
        }
    }
    for(int j=0;j<3;++j) {
        o[j]=world[12+j];
        for(int k=0;k<3;++k) {
            o[j]+=rear[k]*world[k*4+j];
            d[j]+=(front[k]-rear[k])*world[k*4+j];
            u[j]+=top[k]*world[k*4+j];
        }
        if(!std::isfinite(o[j]) || !std::isfinite(d[j]) || !std::isfinite(u[j]))return false;
    }
    float length=std::sqrt(d[0]*d[0]+d[1]*d[1]+d[2]*d[2]);
    if(!std::isfinite(length) || length<1e-6f)return false;
    for(float& v:d)v/=length;
    const float along=u[0]*d[0]+u[1]*d[1]+u[2]*d[2];
    for(int j=0;j<3;++j)u[j]-=along*d[j];
    length=std::sqrt(u[0]*u[0]+u[1]*u[1]+u[2]*u[2]);
    if(!std::isfinite(length) || length<1e-6f)return false;
    for(int j=0;j<3;++j){origin[j]=o[j];direction[j]=d[j];up[j]=u[j]/length;}
    return true;
}
}
