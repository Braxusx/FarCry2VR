#pragma once
#include "pose_authority.h"
#include "weapon_model.h"
#include <algorithm>

namespace fc2vr::weapons {
// Rounded from the shipped Ithaca SLIDE travel: 0.385884 -> 0.297078 m.
inline constexpr float kPumpTravel=.089f,kPumpRear=.075f,kPumpFront=.012f,kPumpLateral=.07f;
inline bool PumpHandSpan(const float* right,const float* left,float scale,float& span) {
    if(!right || !left || !std::isfinite(scale) || scale<=.01f) return false;
    float length2=0;
    for(int i=0;i<3;++i) {const float d=(left[i]-right[i])/scale;length2+=d*d;}
    if(!std::isfinite(length2) || length2<=.05f*.05f || length2>=1.f) return false;
    span=std::sqrt(length2);return true;
}
inline bool IthacaSlideHandTravel(const float* root,const float* attachment,float fraction,float* out) {
    if(!out || !model_detail::Finite(root) || !model_detail::Finite(attachment)
        || !std::isfinite(fraction) || fraction<0 || fraction>1) return false;
    float travel[3]{};
    for(int col=0;col<3;++col) for(int row=0;row<3;++row)
        travel[col]-=kPumpTravel*fraction*root[4+row]*attachment[row*4+col];
    for(float value:travel) if(!std::isfinite(value)) return false;
    for(int i=0;i<3;++i) out[i]=travel[i];
    return true;
}
struct PumpSample {
    std::uintptr_t owner=0;
    std::uint64_t cycle=0,nowMs=0;
    fc2vr::authority::Stamp source{},current{};
    bool enabled=false,allowed=false,leftTracked=false,rightTracked=false,grip=false;
    // Shortening of the steered two-hand span, in metres. Positive pulls
    // toward the receiver. Capture/regrip retains the current slide fraction.
    float pullbackMeters=0,lateralMeters=0;
};
struct PumpOutput {
    bool active=false,gripping=false,captureReference=false,rearmed=false;
    bool reachedRear=false,returnedFront=false,atRear=false,completed=false;
    float fraction=0;
};
class PumpStroke {
    std::uintptr_t owner=0;
    std::uint64_t cycle=0;
    fc2vr::authority::Stamp previous{};
    bool haveSource=false,armed=false,held=false,rear=false,cycleRear=false,done=false;
    float fraction=0,lastPull=0;
    void LoseReference() {armed=held=rear=cycleRear=false;}
    PumpOutput Output() const {PumpOutput out;out.gripping=held;out.atRear=rear;out.fraction=fraction;return out;}
public:
    void Clear() {*this={};}
    PumpOutput Update(const PumpSample& input) {
        if(input.owner && input.owner!=owner) {Clear();owner=input.owner;cycle=input.cycle;}
        if(owner && input.owner==owner && input.cycle!=cycle) {cycle=input.cycle;cycleRear=done=false;}
        const bool fresh=input.owner && input.owner==owner && input.enabled && input.allowed
            && input.leftTracked && input.rightTracked
            && fc2vr::authority::Fresh(input.source,input.current,input.nowMs,0)
            && fc2vr::authority::Fresh(input.source,input.current,input.nowMs,1)
            && std::isfinite(input.pullbackMeters) && std::isfinite(input.lateralMeters)
            && input.lateralMeters>=0 && input.lateralMeters<=kPumpLateral
            && std::fabs(input.pullbackMeters)<=.5f;
        if(!fresh) {LoseReference();return Output();}
        const bool changed=haveSource && (input.source.generation!=previous.generation
            || input.source.handGeneration[0]!=previous.handGeneration[0]
            || input.source.handGeneration[1]!=previous.handGeneration[1]);
        if(changed) LoseReference();
        // A render/game callback can consume one XR sample more than once.
        // It may display the last position, but cannot emit another stroke edge.
        if(haveSource && !changed && input.source.sequence<=previous.sequence) {
            auto out=Output();out.active=true;return out;
        }
        const auto elapsed=haveSource && input.source.receivedMs>=previous.receivedMs
            ? input.source.receivedMs-previous.receivedMs : 0;
        if(haveSource && (input.source.receivedMs<previous.receivedMs || elapsed>fc2vr::authority::MaxAgeMs)) LoseReference();
        previous=input.source;haveSource=true;
        auto out=Output();out.active=true;
        if(!input.grip) {
            out.rearmed=!armed;armed=true;held=false;out.gripping=false;return out;
        }
        if(!armed) return out;
        if(!held) {
            held=true;lastPull=fraction*kPumpTravel;
            out.gripping=true;out.captureReference=true;return out;
        }
        // Reject a discontinuous pose jump. This bound permits a quick manual
        // stroke, while requiring more than one 90 Hz sample for its full travel.
        const float maximumStep=(std::min)(.15f,.035f+.003f*static_cast<float>(elapsed));
        if(std::fabs(input.pullbackMeters-lastPull)>maximumStep) {
            LoseReference();out=Output();out.active=true;return out;
        }
        lastPull=input.pullbackMeters;
        fraction=(std::max)(0.f,(std::min)(1.f,input.pullbackMeters/kPumpTravel));
        // Mechanical detents occur on every full stroke, including an empty
        // idle rack and further strokes after a shot is already chambered.
        // Gameplay completion still consumes each native-shot token once.
        if(!rear && input.pullbackMeters>=kPumpRear) {rear=cycleRear=true;out.reachedRear=true;}
        if(rear && input.pullbackMeters<=kPumpFront) {
            rear=false;out.returnedFront=true;
            if(cycle && cycleRear && !done) {done=true;out.completed=true;}
            cycleRear=false;
        }
        out.gripping=held;out.atRear=rear;out.fraction=fraction;return out;
    }
};

// Use the immutable native local bind position, never a model pose that may
// already contain our previous manual stroke. The shipped LOD0 fore-end is
// SLIDE02 (8), while SLIDE (7) carries the receiver strip and coarser LOD
// fore-end. Both are root children sharing the same native pump rail.
// Their orientation/scale/W and locals stay native. Byte +0x94 is set
// exactly as native PoseBones/SetModel do: both
// hierarchy consumers skip local recomputation when that byte is nonzero.
inline constexpr int IthacaPumpBones[2]={7,8};
template<class Bone> bool DriveIthacaSlide(const AttachmentOwner& saved,const AttachmentOwner& current,
    std::uint64_t now,std::uint64_t published,bool enabled,bool allowed,int attachmentBone,const float* offset,
    Bone* bones,int count,float fraction) {
    if(!enabled || !allowed || !SameAttachment(saved,current) || now<published || now-published>250
        || reinterpret_cast<std::uintptr_t>(bones)!=current.bones || !IsIthacaRig(bones,count)
        || (attachmentBone!=current.hand && !CameraTransition(current,attachmentBone,offset))
        || !std::isfinite(fraction) || fraction<0 || fraction>1
        || !model_detail::Finite(bones[0].model)) return false;
    const double determinant=model_detail::Determinant(bones[0].model);
    if(!std::isfinite(determinant) || std::fabs(determinant)<1e-8) return false;
    // Validate and stage both parts before publishing either one.
    float position[2][3];
    for(int part=0;part<2;++part) {
        const auto& bone=bones[IthacaPumpBones[part]];
        if(!model_detail::Finite(bone.model) || !model_detail::Finite(bone.local)) return false;
        const float local[3]={bone.local[12],bone.local[13]-kPumpTravel*fraction,bone.local[14]};
        for(int col=0;col<3;++col) {
            double value=bones[0].model[12+col];
            for(int row=0;row<3;++row) value+=double(local[row])*bones[0].model[row*4+col];
            position[part][col]=static_cast<float>(value);
            if(!std::isfinite(position[part][col])) return false;
        }
    }
    for(int part=0;part<2;++part) {
        auto& bone=bones[IthacaPumpBones[part]];
        for(int col=0;col<3;++col) bone.model[12+col]=position[part][col];
        bone.locked=1;
    }
    return true;
}

// Native model authority survives the hierarchy pass. Borrow it only until
// the next native producer/publication call, then put back the precise native
// translation and byte that we replaced. A later native model edit supersedes
// the lease; it must never be overwritten by our restoration. The caller owns
// synchronization/readable-memory checks and keeps a lease per exact rig.
class PumpSlideLease {
    AttachmentOwner owner{};
    float before[2][16]{},written[2][16]{};
    std::uint8_t locked[2]{};
    bool active=false;
public:
    bool Active() const {return active;}
    template<class Bone> bool Restore(const AttachmentOwner& current,Bone* bones,int count) {
        if(!active || !SameAttachment(owner,current)
            || reinterpret_cast<std::uintptr_t>(bones)!=owner.bones || !IsIthacaRig(bones,count)) return false;
        active=false;
        bool restored=false;
        for(int part=0;part<2;++part) {
            auto& bone=bones[IthacaPumpBones[part]];
            // Native may have replaced only one part. Retire its old lease
            // without stranding our override on the other unchanged part.
            if(bone.locked!=1 || std::memcmp(bone.model,written[part],sizeof written[part])) continue;
            for(int col=12;col<15;++col) bone.model[col]=before[part][col];
            bone.locked=locked[part];restored=true;
        }
        return restored;
    }
    template<class Bone> bool Apply(const AttachmentOwner& saved,const AttachmentOwner& current,
        std::uint64_t now,std::uint64_t published,bool enabled,bool allowed,int attachmentBone,const float* offset,
        Bone* bones,int count,float fraction) {
        // The ordinary adapter restores before invoking native code. Also
        // protect repeated application with no intervening producer callback.
        if(active && !SameAttachment(owner,current)) return false;
        Restore(current,bones,count);
        if(!bones || count!=IthacaBoneCount) return false;
        float native[2][16];std::uint8_t nativeLocked[2];
        for(int part=0;part<2;++part) {
            std::memcpy(native[part],bones[IthacaPumpBones[part]].model,sizeof native[part]);
            nativeLocked[part]=bones[IthacaPumpBones[part]].locked;
        }
        if(!DriveIthacaSlide(saved,current,now,published,enabled,allowed,attachmentBone,offset,bones,count,fraction)) return false;
        owner=current;std::memcpy(before,native,sizeof before);
        for(int part=0;part<2;++part) {
            std::memcpy(written[part],bones[IthacaPumpBones[part]].model,sizeof written[part]);
            locked[part]=nativeLocked[part];
        }
        active=true;
        return true;
    }
};
}
