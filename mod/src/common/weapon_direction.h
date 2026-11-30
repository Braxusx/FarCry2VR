#pragma once
#include <cmath>
#include <cstdint>

namespace fc2vr::weapons {
struct DirectionOwner {
    std::uintptr_t weapon=0,entity=0,skeleton=0;
    std::uint32_t key=0;
};
inline bool SameDirectionOwner(const DirectionOwner& saved,const DirectionOwner& current) {
    return saved.weapon && saved.entity && saved.skeleton && saved.key && saved.key!=0xffffffffu
        && saved.weapon==current.weapon && saved.entity==current.entity
        && saved.skeleton==current.skeleton && saved.key==current.key;
}
inline bool SavedDirectionMatrix(const float* matrix,float maxDistance) {
    if(!matrix) return false;
    for(unsigned i=0;i<16;++i) if(!std::isfinite(matrix[i])) return false;
    if(std::fabs(matrix[3])>.0001f || std::fabs(matrix[7])>.0001f ||
        std::fabs(matrix[11])>.0001f || std::fabs(matrix[15]-1)>.0001f) return false;
    float distance=0;for(unsigned i=12;i<15;++i) distance+=matrix[i]*matrix[i];
    if(distance>maxDistance*maxDistance) return false;
    for(unsigned row=0;row<3;++row) for(unsigned other=row;other<3;++other) {
        float dot=0;for(unsigned axis=0;axis<3;++axis) dot+=matrix[row*4+axis]*matrix[other*4+axis];
        if(std::fabs(dot-(row==other?1.f:0.f))>.002f) return false;
    }
    return true;
}
// H is the saved hand relative to the native camera; O is the same weapon
// type's saved offset on that hand. With native row vectors, O*H maps weapon
// to camera. Camera forward is -Z. Its inverse rotation is the transpose,
// including a valid reflected basis; translation cannot affect direction.
// This supplies only an initial direction. Live hip/ADS learning may replace it.
inline bool SavedWeaponDirection(const DirectionOwner& saved,const DirectionOwner& current,
                                 const float* handFromCamera,const float* weaponFromHand,float* output) {
    if(!output || !SameDirectionOwner(saved,current) || !SavedDirectionMatrix(handFromCamera,2.f)
        || !SavedDirectionMatrix(weaponFromHand,.3f)) return false;
    float direction[3]{};
    for(unsigned row=0;row<3;++row)
        for(unsigned axis=0;axis<3;++axis)
            direction[row]-=weaponFromHand[row*4+axis]*handFromCamera[axis*4+2];
    const float length=std::sqrt(direction[0]*direction[0]+direction[1]*direction[1]+direction[2]*direction[2]);
    if(!std::isfinite(length) || length<.99f || length>1.01f) return false;
    for(float& value:direction) value/=length;
    // Match the existing live gun-direction learner's forward plausibility.
    // Empty-hand, melee and unrelated special poses cannot seed a gun's aim.
    if(direction[0]<=.8f) return false;
    for(unsigned i=0;i<3;++i) output[i]=direction[i];
    return true;
}
} // namespace fc2vr::weapons
