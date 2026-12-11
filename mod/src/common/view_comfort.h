#pragma once
#include "pose_frame.h"
#include <cmath>

namespace fc2vr::tracking {
struct ViewComfortResult {
    GameBasis basis{};
    BodyAnchor bodyAnchor{};
    bool active=false, yawSuppressed=false, positionSuppressed=false;
};

// Presentation only. The caller must first match the ORIGINAL native camera to
// its BodyPose, retain that native identity, and pass the resulting sample here.
// No live pawn reads, native angle writes, shot changes or input integration.
class ShotViewComfort {
    static constexpr float pi=3.14159265358979323846f;
    static constexpr double minimumRecoveryMs=500, settledMs=100, maximumRecoveryMs=5000;
    bool haveOwner=false, haveBaseline=false, active=false;
    std::uintptr_t skeleton=0, graphics=0, pawnData=0, weapon=0;
    std::uint32_t desiredStance=0, effectiveStance=0;
    std::uint64_t lastSequence=0, lastShot=0;
    double lastTime=0, latestShotTime=0, settledSince=-1;
    Vec3 baselineOffset{},previousRoot{},previousOffset{}; // baseline offset in native right, forward and up
    float baselineYaw=0;
    bool trackingOwnsHeading=false;
    ViewComfortResult cached{};

    static bool Finite(Vec3 v) { return std::isfinite(v.x)&&std::isfinite(v.y)&&std::isfinite(v.z); }
    static float Wrap(float angle) {
        return std::remainder(angle,2*pi);
    }
    static Vec3 Root(const BodyPose& scene) { return {scene.root[12],scene.root[13],scene.root[14]}; }
    static GameBasis Heading(float yaw,Vec3 position) {
        GameBasis result;
        result.F={std::cos(yaw),std::sin(yaw),0};
        result.R={result.F.y,-result.F.x,0};result.P=position;
        return result;
    }
    static Vec3 Offset(const GameBasis& raw,const BodyPose& scene,const GameBasis& source) {
        const auto offset=Subtract(raw.P,Root(scene));
        return {DotProduct(offset,source.R),DotProduct(offset,source.F),offset.z};
    }
    static bool Valid(const GameBasis& raw,const BodyPose& scene,bool exactCamera=true) {
        const auto& native=scene.nativeView;
        if(!scene.valid || !scene.sequence || !scene.skeleton || !scene.graphics || !native.valid
            || !native.pawnData || !native.weapon || !std::isfinite(scene.timeMs)
            || !std::isfinite(native.timeMs) || scene.timeMs<=0
            || std::fabs(scene.timeMs-native.timeMs)>5
            || !Finite(raw.P) || !Finite(raw.R) || !Finite(raw.U) || !Finite(raw.F)
            || !Finite(scene.camera)) return false;
        for(float value:scene.root) if(!std::isfinite(value)) return false;
        for(float value:native.angles) if(!std::isfinite(value)) return false;
        if(native.shotSequence && (!std::isfinite(native.shotTimeMs) || native.shotTimeMs<=0
            || native.shotTimeMs>scene.timeMs+2)) return false;
        const auto error=Subtract(raw.P,scene.camera);
        const float matchRadiusSquared=exactCamera?.0000011f:.0064f;
        if(DotProduct(error,error)>matchRadiusSquared) return false;
        // Desired/effective LookAngles agreed throughout the measured GOG run.
        // A different native control blend needs its own evidence, not a guess.
        return std::fabs(Wrap(native.angles[2]-native.angles[8]))<=0.000872665f;
    }
    bool SameOwner(const BodyPose& scene) const {
        const auto& native=scene.nativeView;
        return haveOwner && skeleton==scene.skeleton && graphics==scene.graphics
            && pawnData==native.pawnData && weapon==native.weapon
            && desiredStance==native.desiredStance && effectiveStance==native.effectiveStance;
    }
    void SeedOwner(const BodyPose& scene) {
        const auto& native=scene.nativeView;
        haveOwner=true;skeleton=scene.skeleton;graphics=scene.graphics;
        pawnData=native.pawnData;weapon=native.weapon;
        desiredStance=native.desiredStance;effectiveStance=native.effectiveStance;
        lastShot=native.shotSequence;
    }
public:
    void Reset() { *this=ShotViewComfort{}; }

    ViewComfortResult Update(const GameBasis& raw,const BodyPose& queued,bool eligible,
                             const BodyPose* newest=nullptr,double now=0,bool trackedHeading=false) {
        if(haveOwner && trackingOwnsHeading!=trackedHeading) Reset();
        ViewComfortResult result{raw};
        const bool exact=Valid(raw,queued);
        const bool freshRoot=eligible && haveBaseline && newest
            && SameOwner(*newest) && Valid(raw,*newest,false)
            && newest->sequence>=lastSequence && now>=newest->timeMs && now-newest->timeMs<=50;
        const bool recentShot=freshRoot && newest->nativeView.shotSequence
            && newest->nativeView.shotTimeMs<=now && now-newest->nativeView.shotTimeMs<350;
        const bool queuedUsable=exact && (!SameOwner(queued) || queued.sequence>=lastSequence);
        const bool queuedBehindShot=recentShot && queued.nativeView.shotSequence<newest->nativeView.shotSequence;
        // A queued draw can still identify the pre-shot Camera bone after the
        // local rig has fired. Once following a firing rig, an older queued
        // sample must not reset the pre-shot baseline or reintroduce the kick.
        const auto rootStep=freshRoot ? Subtract(Root(*newest),previousRoot) : Vec3{};
        const bool recover=freshRoot && (active || recentShot)
            && (!queuedUsable || queuedBehindShot) && DotProduct(rootStep,rootStep)<.01f;
        const BodyPose& scene=recover?*newest:queued;
        if(!eligible || (!queuedUsable && !recover)
            || scene.nativeView.desiredStance!=scene.nativeView.effectiveStance) {
            Reset();return result;
        }
        const auto& native=scene.nativeView;
        if(!SameOwner(scene) || scene.sequence<lastSequence || scene.timeMs<lastTime
            || (lastTime>0 && scene.timeMs-lastTime>250) || native.shotSequence<lastShot) {
            Reset();SeedOwner(scene);trackingOwnsHeading=trackedHeading;
        }
        if(scene.sequence==lastSequence) {
            if(!active) return result;
            result=cached;
            if(trackedHeading) { result.basis.R=raw.R;result.basis.U=raw.U;result.basis.F=raw.F; }
            return result;
        }

        // Static Euler evidence and 240 captured deliberate-turn frames establish
        // this conversion: native LookAngles Z rotates a +Y forward direction.
        const float yaw=Wrap(native.angles[2]+pi*.5f);
        const auto source=Heading(yaw,Root(scene));
        const auto offset=Offset(raw,scene,source);
        // With headset body turning, BodyYawBasis has already removed the
        // physical turn from the camera. LookAngles still includes it.
        // Use that angle only to carry the eye offset around the pawn.
        const float residual=trackedHeading ? 0.f : Wrap(std::atan2(raw.F.y,raw.F.x)-yaw);
        const double age=native.shotSequence ? scene.timeMs-native.shotTimeMs : maximumRecoveryMs+1;
        const bool newShot=native.shotSequence>lastShot;
        if(newShot && haveBaseline && age>=-2 && age<250) {
            active=true;latestShotTime=native.shotTimeMs;settledSince=-1;
        }
        lastShot=native.shotSequence;

        if(active) {
            const auto difference=Subtract(offset,baselineOffset);
            const float distance2=DotProduct(difference,difference);
            const auto step=Subtract(offset,previousOffset);
            const float angle=std::fabs(Wrap(residual-baselineYaw));
            const double sinceShot=scene.timeMs-latestShotTime;
            // Sustained fire produces a gradual stock camera offset, well above
            // 8 cm with the M249. Keep the pre-shot offset through that drift.
            // A discontinuous step or posture change still ends the correction.
            const bool discontinuity=DotProduct(step,step)>.07f*.07f;
            if(discontinuity || distance2>.40f*.40f || std::fabs(difference.z)>.12f
                || angle>15*pi/180 || sinceShot>maximumRecoveryMs) {
                active=false;haveBaseline=false;settledSince=-1;
            } else {
                const bool settled=sinceShot>=minimumRecoveryMs
                    && distance2<=0.001f*0.001f && angle<=0.05f*pi/180;
                if(!settled) settledSince=-1;
                else if(settledSince<0) settledSince=scene.timeMs;
                if(settled && scene.timeMs-settledSince>=settledMs) active=false;
                if(active) {
                    const auto position=Add(Add(Add(Root(scene),Scale(source.R,baselineOffset.x)),
                        Scale(source.F,baselineOffset.y)),Vec3{0,0,baselineOffset.z});
                    if(!trackedHeading) result.basis=Heading(Wrap(yaw+baselineYaw),position);
                    result.basis.P=position;
                    result.bodyAnchor=AnchorFor(scene,true);
                    result.active=result.positionSuppressed=true;
                    result.yawSuppressed=!trackedHeading;
                }
            }
        }
        // Never learn a baseline from the first frame of an already active shot.
        // Between confirmed shots retain the exact native view, including turns.
        if(exact && !active && age>=minimumRecoveryMs && std::fabs(residual)<=15*pi/180) {
            baselineOffset=offset;baselineYaw=residual;haveBaseline=true;
        }
        previousRoot=Root(scene);previousOffset=offset;lastSequence=scene.sequence;lastTime=scene.timeMs;cached=result;
        return result;
    }
};
} // namespace fc2vr::tracking
