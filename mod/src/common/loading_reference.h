#pragma once
#include "body_pose.h"

namespace fc2vr::tracking {
// The game owner can retire a load/pawn after the renderer has already rebased.
// A zero epoch means arms has not initialized its ledger yet.
inline bool RoomScaleReferenceChanged(std::uint64_t referenceEpoch,std::uint64_t ownerEpoch) {
    return ownerEpoch!=0 && referenceEpoch!=ownerEpoch;
}
// Save loading can keep the pause/default input map while replacing the entire
// world. Native loading ownership/artwork invalidates its tracking reference;
// only a new local body in the rendered scene may release that transition.
class LoadingReference {
    bool pending=false;
    double lastLoadingMs=0;
public:
    bool Observe(double nowMs) {
        if(!std::isfinite(nowMs))return false;
        const bool entered=!pending;
        pending=true;lastLoadingMs=nowMs;return entered;
    }
    bool Pending()const{return pending;}
    static bool SceneReady(const BodyPose& body,Vec3 camera,double nowMs,double afterMs) {
        if(!OwnerFor(body,nowMs).skeleton || body.timeMs<afterMs)return false;
        for(float v:body.root)if(!std::isfinite(v))return false;
        const float x=body.camera.x-camera.x,y=body.camera.y-camera.y,z=body.camera.z-camera.z;
        const float distance=x*x+y*y+z*z;
        // The animation worker may be one movement step ahead of the queued
        // camera. A placeholder/previous world must not qualify as that body.
        return std::isfinite(distance)&&distance<=.75f*.75f;
    }
    bool HasCurrentPlayer(bool loading,bool gameplay,const BodyPose& body,Vec3 camera,double nowMs)const {
        return !loading&&gameplay&&SceneReady(body,camera,nowMs,pending?lastLoadingMs:0);
    }
    bool Ready(bool loading,bool tracked,bool gameplay,const BodyPose& body,Vec3 camera,double nowMs)const {
        return tracked&&HasCurrentPlayer(loading,gameplay,body,camera,nowMs);
    }
    void Rebased(){pending=false;}
};
}
