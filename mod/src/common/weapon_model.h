#pragma once
#include "weapon_attachment.h"
#include <cstddef>

namespace fc2vr::weapons {
// Exact Ithaca animation rig: LKS names/order and parent links, corroborated
// by the native hold key 29630135. A small skeleton alone is not ownership.
inline constexpr int IthacaBoneCount=10;
inline constexpr std::uint32_t IthacaBoneHashes[IthacaBoneCount]={
    0x5625AB59,0x4AEBF7F3,0x9BB5F9D3,0x42ACFE7D,0xD431B68E,
    0xAF2676DA,0xDE8C7427,0x85BB2CD2,0xD79E3B49,0xF8365443
};
template<class Bone> bool IsIthacaRig(const Bone* bones,int count) {
    if(!bones || count!=IthacaBoneCount) return false;
    for(int i=0;i<count;++i)
        if(bones[i].hash!=IthacaBoneHashes[i] || bones[i].parent!=(i?0:-1)) return false;
    return true;
}

namespace model_detail {
inline double Determinant(const float* m) {
    return double(m[0])*(double(m[5])*m[10]-double(m[6])*m[9])
        -double(m[1])*(double(m[4])*m[10]-double(m[6])*m[8])
        +double(m[2])*(double(m[4])*m[9]-double(m[5])*m[8]);
}
inline bool Finite(const float* m) {
    if(!m) return false;
    for(int i=0;i<16;++i) if(!std::isfinite(m[i])) return false;
    return true;
}
// The engine uses the XYZ affine rows; W-column payloads are retained exactly.
// Compute a row-vector delta inverse(currentRoot) * settledRoot. General
// invertible bases are supported, including reflection and uniform scaling.
inline bool RootDelta(const float* current,const float* settled,double delta[4][3]) {
    if(!Finite(current) || !Finite(settled)) return false;
    const double determinant=Determinant(current),restDeterminant=Determinant(settled);
    if(!std::isfinite(determinant) || !std::isfinite(restDeterminant)
        || std::fabs(determinant)<1e-8 || std::fabs(restDeterminant)<1e-8) return false;
    const double a=current[0],b=current[1],c=current[2],d=current[4],e=current[5],f=current[6],
        g=current[8],h=current[9],i=current[10];
    const double inverse[3][3]={
        {(e*i-f*h)/determinant,(c*h-b*i)/determinant,(b*f-c*e)/determinant},
        {(f*g-d*i)/determinant,(a*i-c*g)/determinant,(c*d-a*f)/determinant},
        {(d*h-e*g)/determinant,(b*g-a*h)/determinant,(a*e-b*d)/determinant}
    };
    for(int row=0;row<3;++row) for(int col=0;col<3;++col) {
        delta[row][col]=0;
        for(int k=0;k<3;++k) delta[row][col]+=inverse[row][k]*settled[k*4+col];
    }
    for(int col=0;col<3;++col) {
        delta[3][col]=settled[12+col];
        for(int k=0;k<3;++k) delta[3][col]-=double(current[12+k])*delta[k][col];
    }
    for(int row=0;row<4;++row) for(int col=0;col<3;++col)
        if(!std::isfinite(delta[row][col])) return false;
    return true;
}
}

// Displayed model matrices only. Every bone keeps its current transform
// relative to the weapon root (including the moving pump, casing and bullet).
// Call after native PoseBones and before native hierarchy/bounds publication.
// The caller validates the rig and its ownership.
template<int MaxBones=64,class Bone> bool AnchorModelRoot(Bone* bones,int count,const float* settledRoot) {
    if(!bones || count<=0 || count>MaxBones || bones[0].parent!=-1) return false;
    double delta[4][3];
    if(!model_detail::RootDelta(bones[0].model,settledRoot,delta)) return false;
    // Validate and stage the complete result before writing any native bone.
    float output[MaxBones][16];
    bool already=true;
    for(int i=0;i<count;++i) {
        const float* model=bones[i].model;
        if(!model_detail::Finite(model)) return false;
        std::memcpy(output[i],model,sizeof output[i]);
        for(int row=0;row<4;++row) for(int col=0;col<3;++col) {
            double value=row==3?delta[3][col]:0;
            for(int k=0;k<3;++k) value+=double(model[row*4+k])*delta[k][col];
            output[i][row*4+col]=static_cast<float>(value);
            if(!std::isfinite(output[i][row*4+col])) return false;
        }
    }
    // Exact root assignment makes repeat calls bitwise idempotent, avoiding
    // repeated floating-point inversion of an already anchored pose.
    for(int row=0;row<4;++row) for(int col=0;col<3;++col) {
        const int index=row*4+col;
        already=already && bones[0].model[index]==settledRoot[index];
        output[0][index]=settledRoot[index];
    }
    if(already) return true;
    for(int i=0;i<count;++i) std::memcpy(bones[i].model,output[i],sizeof output[i]);
    return true;
}

template<class Bone> bool AnchorIthacaRoot(const AttachmentOwner& saved,const AttachmentOwner& current,
    std::uint64_t now,std::uint64_t published,bool enabled,bool allowed,int attachmentBone,const float* offset,
    Bone* bones,int count,const float* settledRoot,int settledCount) {
    if(!enabled || !allowed || !SameAttachment(saved,current) || now<published || now-published>250
        || reinterpret_cast<std::uintptr_t>(bones)!=current.bones || settledCount!=IthacaBoneCount
        || !IsIthacaRig(bones,count)
        || (attachmentBone!=current.hand && !CameraTransition(current,attachmentBone,offset))) return false;
    return AnchorModelRoot<IthacaBoneCount>(bones,count,settledRoot);
}
}
