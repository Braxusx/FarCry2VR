#pragma once
#include "pose_frame.h"
#include "native_pistol_pose.h"
#include <algorithm>

namespace fc2vr::mortar {
struct AuthoredPose {
    static constexpr int BoneCount=8;
    static constexpr size_t ModelBytes=(1+BoneCount)*sizeof(presentation::Matrix);
    static constexpr size_t LegacyBytes=8+ModelBytes+12+presentation::NativePistolPoses::RecordBytes;
    static constexpr size_t FileBytes=LegacyBytes+presentation::NativePistolPoses::RecordBytes;
    presentation::Matrix basis{},bones[BoneCount]{};
    presentation::NativePistolPose shell{},rightGrip{};
};

inline bool ParseAuthoredPose(const uint8_t* bytes,size_t size,AuthoredPose& out) {
    if(!bytes || (size!=AuthoredPose::LegacyBytes && size!=AuthoredPose::FileBytes))return false;
    const bool withGrip=size==AuthoredPose::FileBytes;
    if(std::memcmp(bytes,withGrip?"FCMP\x02\0\0\0":"FCMP\x01\0\0\0",8))return false;
    AuthoredPose pose;
    std::memcpy(pose.basis.data(),bytes+8,sizeof pose.basis);
    std::memcpy(pose.bones,bytes+8+sizeof pose.basis,sizeof pose.bones);
    if(!presentation::detail::Rigid(pose.basis) || presentation::PoseDistance(pose.basis,presentation::Identity())>.001f)return false;
    for(const auto& bone:pose.bones)
        if(!presentation::detail::Rigid(bone) || presentation::PoseDistance(bone,presentation::Identity())>1.f)return false;
    presentation::NativePistolPoses shell;
    constexpr auto shellOffset=8+AuthoredPose::ModelBytes;
    if(!presentation::ParseNativePistolPoses(bytes+shellOffset,size-shellOffset,shell) || !shell.Find(11))return false;
    pose.shell=*shell.Find(11);
    if(withGrip) {
        const auto* right=shell.Find(12);
        if(!right)return false;
        pose.rightGrip=*right;
    }
    // Fitted with the shipped shell and skinned glove in this authored pose.
    // The joint average lies toward the heel of the hand and buries the shell.
    pose.shell.wrist[12]=.106f;
    pose.shell.wrist[13]=.039f;
    pose.shell.wrist[14]=-.013f;
    out=pose;
    return true;
}

struct Look {
    float pitch=0,yaw=0;
    bool valid=false;

    tracking::Vec3 Forward() const {
        const float horizontal=std::cos(pitch);
        return {-horizontal*std::sin(yaw),horizontal*std::cos(yaw),std::sin(pitch)};
    }
};

struct Placement {
    bool requested=false,planted=false;
    float ground=0;
    tracking::Vec3 viewBase{};
    std::uint64_t lastHeld=0;

    void Update(bool tracked,bool held,bool nativeRequest,bool nativeAttached,
        float scale,tracking::Vec3 view,bool groundContact,float groundZ,std::uint64_t now) {
        if(!tracked) {
            if(!lastHeld || now<lastHeld || now-lastHeld>300)*this={};
            return;
        }
        if(!held || !std::isfinite(scale) || scale<=0) {
            *this={};
            return;
        }
        lastHeld=now;
        if(requested) {
            planted=planted || (nativeRequest&&nativeAttached);
            return;
        }
        if(!groundContact || !std::isfinite(view.x) || !std::isfinite(view.y)
            || !std::isfinite(view.z) || !std::isfinite(groundZ))return;
        requested=true;
        ground=groundZ;
        viewBase=view;
    }
};

struct Flight {float distance=0,seconds=0;};
inline bool SelectFlight(float pitch,float nearPitch,float farPitch,Flight nearFlight,Flight farFlight,Flight& out) {
    const float span=farPitch-nearPitch;
    if(!std::isfinite(pitch) || !std::isfinite(span) || std::fabs(span)<.001f)return false;
    const float weight=std::clamp((pitch-nearPitch)/span,0.f,1.f);
    const Flight flight{nearFlight.distance+(farFlight.distance-nearFlight.distance)*weight,
        nearFlight.seconds+(farFlight.seconds-nearFlight.seconds)*weight};
    if(!(flight.distance>=1.f && flight.distance<=600.f && flight.seconds>=.2f && flight.seconds<=20.f))return false;
    out=flight;
    return true;
}

struct ShotPlan {
    tracking::Vec3 origin{},target{},velocity{};
    bool valid=false;
};

inline ShotPlan PlanShot(tracking::Vec3 origin,tracking::Vec3 target,float seconds) {
    using namespace tracking;
    constexpr float gravity=9.8f; // Dunia's mortar launch constant in both local profiles.
    if(!(seconds>=.2f && seconds<=20.f))return {};
    auto velocity=Scale(Subtract(target,origin),1.f/seconds);
    velocity.z+=.5f*gravity*seconds;
    if(!std::isfinite(velocity.x) || !std::isfinite(velocity.y) || !(velocity.z>0 && velocity.z<120.f))return {};
    return {origin,target,velocity,true};
}

inline constexpr std::uint64_t AimProbeMs=50;
struct AimEstimate {float distance=0,ground=0;};
struct AimPreview {
    AimEstimate start{},target{};
    std::uint64_t sampled=0,lastHit=0;

    AimEstimate Estimate(std::uint64_t now) const {
        const float t=now<=lastHit?0.f:std::min(1.f,float(now-lastHit)/AimProbeMs);
        return {start.distance+(target.distance-start.distance)*t,start.ground+(target.ground-start.ground)*t};
    }
    bool Visible(std::uint64_t now) const {
        return lastHit && now>=lastHit && now-lastHit<=2*AimProbeMs;
    }
    void Sample(std::uint64_t now,bool hit,AimEstimate point={}) {
        sampled=now;
        if(!hit)return;
        start=Visible(now)?Estimate(now):point;
        target=point;
        lastHit=now;
    }
};

inline tracking::Vec3 ViewOrigin(const Placement& state,float headOffset,float scale) {
    auto origin=state.viewBase;
    origin.z=std::max(origin.z,state.ground+.52f*scale-headOffset);
    return origin;
}
}
