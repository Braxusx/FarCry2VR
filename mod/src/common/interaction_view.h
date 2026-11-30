#pragma once
#include "pose_frame.h"
#include <limits>
#include <cmath>

namespace fc2vr::interaction {
struct Ray { tracking::Vec3 origin{}, direction{}; bool valid=false; };
inline Ray MakeRay(tracking::Vec3 origin,tracking::Vec3 direction,bool allowed) {
    Ray ray;
    if (!allowed || !std::isfinite(origin.x) || !std::isfinite(origin.y) || !std::isfinite(origin.z)) return ray;
    float length=std::sqrt(direction.x*direction.x+direction.y*direction.y+direction.z*direction.z);
    if (!std::isfinite(length) || length<0.5f || length>1.5f) return ray;
    ray={origin,{direction.x/length,direction.y/length,direction.z/length},true}; return ray;
}
enum class GripSurface { None, Climb, Use };
struct GripContacts {
    float use=std::numeric_limits<float>::infinity();
    float climb=std::numeric_limits<float>::infinity();
    void Add(GripSurface surface,float distance) {
        if(!std::isfinite(distance) || distance<0) return;
        if(surface==GripSurface::Use && distance<use) use=distance;
        if(surface==GripSurface::Climb && distance<climb) climb=distance;
    }
    void AddNearbyUsePoint(tracking::Vec3 hand,tracking::Vec3 hit,tracking::Vec3 point) {
        // A door can have a separate collision mesh. Measure the reach to the
        // authored point itself so a closer wall keeps its own contact.
        const auto offset=tracking::Subtract(hit,point);
        if(tracking::DotProduct(offset,offset)<.15f*.15f) {
            const auto reach=tracking::Subtract(hand,point);
            Add(GripSurface::Use,std::sqrt(tracking::DotProduct(reach,reach)));
        }
    }
    GripSurface Nearest() const {
        // A door can share a few millimetres of collision with its frame.
        if(std::isfinite(use) && use<=climb+.025f) return GripSurface::Use;
        return std::isfinite(climb)?GripSurface::Climb:GripSurface::None;
    }
};
// Native aim helpers use a quaternion rotating game +Y onto the aim direction.
inline bool Rotation(const Ray& ray,float q[4]) {
    if (!ray.valid) return false;
    q[0]=ray.direction.z; q[1]=0; q[2]=-ray.direction.x;
    // Avoid cancellation near a physical 180-degree turn. Only the exactly
    // opposite direction needs an arbitrary rotation axis.
    const float transverse=ray.direction.x*ray.direction.x+ray.direction.z*ray.direction.z;
    q[3]=ray.direction.y<0 ? transverse/(1-ray.direction.y) : 1+ray.direction.y;
    if(transverse<1e-12f && ray.direction.y<0) { q[0]=0;q[1]=0;q[2]=1;q[3]=0; }
    float n=std::sqrt(q[0]*q[0]+q[1]*q[1]+q[2]*q[2]+q[3]*q[3]);
    for(int i=0;i<4;++i) q[i]/=n;
    return true;
}
}
