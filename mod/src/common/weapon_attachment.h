#pragma once
#include <cstdint>
#include <cmath>
#include <cstring>
namespace fc2vr::weapons {
struct AttachmentOwner {
    std::uintptr_t weapon=0,entity=0,attachment=0,parent=0,graphics=0,skeleton=0,bones=0;
    int hand=-1,camera=-1;
    std::uintptr_t parentSkeleton=0;
};
inline bool SameAttachment(const AttachmentOwner& a,const AttachmentOwner& b) {
    return a.weapon && a.entity && a.attachment && a.parent && a.graphics && a.skeleton && a.bones
        && a.hand>=0 && a.camera>=0 && a.hand!=a.camera
        && a.weapon==b.weapon && a.entity==b.entity && a.attachment==b.attachment && a.parent==b.parent
        && a.graphics==b.graphics && a.skeleton==b.skeleton && a.bones==b.bones
        && a.hand==b.hand && a.camera==b.camera
        && a.parentSkeleton && a.parentSkeleton==b.parentSkeleton;
}
inline bool ValidParentRig(std::uintptr_t expected,std::uintptr_t actual,int count,int hand,int camera) {
    return expected && expected==actual && count>0 && count<=1024
        && hand>=0 && hand<count && camera>=0 && camera<count && hand!=camera;
}
inline bool CameraTransition(const AttachmentOwner& owner,int bone,const float* offset) {
    if(!offset || bone!=owner.camera) return false;
    for(int i=0;i<16;++i) if(!std::isfinite(offset[i])) return false;
    return std::fabs(offset[12])<.001f && std::fabs(offset[13])<.001f && std::fabs(offset[14])<.001f;
}
inline constexpr std::uint64_t ScopeAttachmentSettleMs=600;
inline bool ScopedAttachment(const AttachmentOwner& saved,const AttachmentOwner& current,
                             std::uint64_t now,std::uint64_t published,std::uint64_t until,
                             bool scoped,bool sights,bool allowed,int bone,const float* offset) {
    if(!scoped || !allowed || (!sights && now>=until) || !SameAttachment(saved,current)
        || now<published || now-published>250 || (bone!=saved.hand && bone!=saved.camera)
        || !offset) return false;
    // Scoped clips can carry a nonzero Camera offset. The verified weapon,
    // parent and active sight transition identify this attachment instead.
    for(int i=0;i<16;++i) if(!std::isfinite(offset[i])) return false;
    return true;
}
inline bool HoldPose(const AttachmentOwner& saved,const AttachmentOwner& current,
                     std::uint64_t now,std::uint64_t published,std::uint64_t until,
                     bool enabled,bool allowed,int bone,int savedCount,int actualCount,
                     const float* offset=nullptr,bool jammed=false) {
    return enabled && allowed && SameAttachment(saved,current) && now>=published && now-published<=250
        && savedCount>0 && savedCount<=64 && savedCount==actualCount
        && (((now<until || jammed) && bone==saved.hand) || CameraTransition(saved,bone,offset));
}
template<class Bone> bool RestoreModelPose(Bone* bones,int count,const float (*rest)[16],int restCount) {
    if(!bones || !rest || count<=0 || count>64 || count!=restCount) return false;
    for(int i=0;i<count;++i) for(int j=0;j<16;++j) if(!std::isfinite(rest[i][j])) return false;
    // Model matrices only: native local animation, flags and events keep running.
    for(int i=0;i<count;++i) std::memcpy(bones[i].model,rest[i],16*sizeof(float));
    return true;
}
// Called BEFORE native attachment-matrix evaluation. Never patch a published
// world matrix or force a holstered/NPC weapon into a player's hand.
inline bool PinAttachment(const AttachmentOwner& saved,const AttachmentOwner& current,
                          std::uint64_t now,std::uint64_t published,bool enabled,bool allowed,
                          bool jammed,bool continuing,int& bone,float* offset,const float* rest) {
    if(!enabled || !allowed || !SameAttachment(saved,current) || now<published || now-published>250
        || !offset || !rest) return false;
    for(int i=0;i<16;++i) if(!std::isfinite(offset[i]) || !std::isfinite(rest[i])) return false;
    const bool camera=CameraTransition(saved,bone,offset);
    if(!camera && !(bone==saved.hand && (jammed || continuing))) return false;
    bone=saved.hand;std::memcpy(offset,rest,16*sizeof(float));return true;
}
}
