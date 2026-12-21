#pragma once
#include "pose_frame.h"
#include <algorithm>
#include <cstdint>
#include <limits>
#include <cmath>
#include <cstring>
#include <string_view>

namespace fc2vr::interaction {
// Dunia's Win32 string stores up to 15 bytes inline. Longer names have a
// pointer in the same slot. The caller consumes the view in the native callback.
template<typename Readable>
std::string_view NativeUseName(const void* nativeString,Readable readable) {
    const auto* bytes=static_cast<const unsigned char*>(nativeString);
    if(!bytes || !readable(bytes,0x1c)) return {};
    std::uint32_t length,capacity;
    std::memcpy(&length,bytes+0x14,sizeof length);
    std::memcpy(&capacity,bytes+0x18,sizeof capacity);
    if(!length || length>255 || length>capacity) return {};
    const char* name=reinterpret_cast<const char*>(bytes+4);
    if(capacity>=16) {
        std::memcpy(&name,bytes+4,sizeof name);
        if(!name || !readable(name,length+1)) return {};
    }
    if(name[length]!=0 || std::memchr(name,0,length)) return {};
    return {name,length};
}
template<typename Readable>
bool SelectedUse(const unsigned char* monitor,std::uint64_t candidate,Readable readable) {
    if(!monitor || candidate==UINT64_MAX || !readable(monitor+0x14,8)) return false;
    std::uint64_t published;
    std::memcpy(&published,monitor+0x14,sizeof published);
    return published==candidate;
}
template<typename Readable>
std::string_view SelectedUseName(const unsigned char* monitor,std::uint64_t candidate,Readable readable) {
    return SelectedUse(monitor,candidate,readable)?NativeUseName(monitor+0x1c,readable):std::string_view{};
}

// Preserve the contact point when the palm is already on the object. A
// reachable object outside the palm moves only through the unoccupied gap.
inline tracking::Vec3 PalmContact(tracking::Vec3 palm,tracking::Vec3 lo,tracking::Vec3 hi) {
    return {std::clamp(palm.x,lo.x,hi.x),std::clamp(palm.y,lo.y,hi.y),std::clamp(palm.z,lo.z,hi.z)};
}
inline bool BodyClearanceNeeded(bool pickup,float mass,float radius) {
    return !pickup && (mass>8.f || radius>.4f);
}
inline float LimitBulkyCarry(tracking::Vec3& target,tracking::Vec3 current,tracking::Vec3 head,float clearance) {
    const float cx=current.x-head.x,cy=current.y-head.y;
    const float currentRadius=std::hypot(cx,cy);
    // A prop can already be inside the usual clearance when touched. It can
    // move outward with the palm without an artificial kick on that first grip.
    const float limit=(std::min)(currentRadius,clearance);
    float dx=target.x-head.x,dy=target.y-head.y;
    float radius=std::hypot(dx,dy);
    if(target.z<head.z+.20f && radius<limit) {
        if(radius<.001f) {dx=cx;dy=cy;radius=currentRadius;}
        target.x=head.x+dx/radius*limit;
        target.y=head.y+dy/radius*limit;
    }
    return currentRadius-clearance;
}
inline bool AtChest(tracking::Vec3 hand,tracking::Vec3 head,tracking::Vec3 forward,float scale) {
    const auto rel=tracking::Subtract(hand,head);
    const float length=std::hypot(forward.x,forward.z);
    if(!(scale>0.f && length>.05f)) return false;
    const float front=(rel.x*forward.x+rel.z*forward.z)/length;
    const float side=(rel.x*forward.z-rel.z*forward.x)/length;
    return rel.y>=-.52f*scale && rel.y<=-.17f*scale && std::fabs(side)<=.22f*scale
        && front>=-.06f*scale && front<=.24f*scale;
}
struct PickupGesture {
    double pressed=0;
    tracking::Vec3 start{};
    bool moved=false,wasOutside=false;
    void Observe(tracking::Vec3 hand,float scale) {
        const auto delta=tracking::Subtract(hand,start);
        moved|=tracking::DotProduct(delta,delta)>.10f*.10f*scale*scale;
    }
    bool Tap(double now) const {return !moved && now>=pressed && now-pressed<=.30;}
    bool Chest(bool inside,bool held) {
        const bool take=inside && (!held || (wasOutside && moved));
        wasOutside|=!inside;
        return take;
    }
};
struct Ray { tracking::Vec3 origin{}, direction{}; bool valid=false; };
inline Ray MakeRay(tracking::Vec3 origin,tracking::Vec3 direction,bool allowed) {
    Ray ray;
    if (!allowed || !std::isfinite(origin.x) || !std::isfinite(origin.y) || !std::isfinite(origin.z)) return ray;
    float length=std::sqrt(direction.x*direction.x+direction.y*direction.y+direction.z*direction.z);
    if (!std::isfinite(length) || length<0.5f || length>1.5f) return ray;
    ray={origin,{direction.x/length,direction.y/length,direction.z/length},true}; return ray;
}
enum class GripSurface { None, Climb, Use };

struct GripOffer {
    static constexpr std::uint64_t NoTarget=UINT64_MAX;
    std::uint64_t id=NoTarget;
    bool vehicleEntry=false;
    std::uint64_t recentVehicle=NoTarget,vehicleAt=0;

    // A remembered seat can help finish a grip, but cannot advertise a new Use.
    bool Current(bool samePlayer,std::uint64_t observedAt,std::uint64_t now) const {
        return samePlayer && id!=NoTarget && now-observedAt<=250;
    }

    std::uint64_t RecentVehicle(std::uint64_t now) const {return now-vehicleAt<=150?recentVehicle:NoTarget;}
    void RememberVehicle(const GripOffer& previous,std::uint64_t candidate,std::uint64_t now) {
        if(vehicleEntry) {recentVehicle=id;vehicleAt=now;}
        else if(id==NoTarget && previous.RecentVehicle(now)!=NoTarget
            && (candidate==NoTarget || candidate==previous.recentVehicle)) {
            recentVehicle=previous.recentVehicle;
            vehicleAt=previous.vehicleAt;
        } else {recentVehicle=NoTarget;vehicleAt=0;}
    }
};

// A squeeze and a palm arriving at a surface need not land on the same game tick.
// Only a new, unclaimed grip can start this window. Retain the original native
// use target so a reach cannot activate something selected after the squeeze.
struct ClimbReach {
    static constexpr std::uint64_t NoTarget=UINT64_MAX;
    static constexpr std::uint64_t WindowMs=350;
    bool pending=false;
    std::uint64_t started=0, sampled=0, useTarget=NoTarget, waitingVehicle=NoTarget;
    tracking::Vec3 lastPalm{};

    void Begin(std::uint64_t now,tracking::Vec3 palm,std::uint64_t target) {
        pending=true; started=sampled=now; lastPalm=palm; useTarget=target; waitingVehicle=NoTarget;
    }
    void ObserveTarget(std::uint64_t target) {
        if(target!=useTarget) useTarget=NoTarget;
    }
    void DisarmUse() {useTarget=waitingVehicle=NoTarget;}
    bool Moved(std::uint64_t now,tracking::Vec3 palm) {
        if(!pending || now-started>WindowMs || now-sampled<18) return false;
        const auto d=tracking::Subtract(palm,lastPalm);
        if(!(tracking::DotProduct(d,d)>=.012f*.012f)) return false;
        sampled=now; lastPalm=palm; return true;
    }
    bool Finish(std::uint64_t now,bool held) {
        if(!pending || (held && now-started<WindowMs)) return false;
        pending=false;
        return useTarget!=NoTarget;
    }

    template<typename Probe>
    GripSurface Step(std::uint64_t now,tracking::Vec3 palm,bool pressed,bool held,bool canClimb,
                     bool allowUse,bool monitored,const GripOffer& offer,Probe probe) {
        const bool canUse=allowUse && (!monitored || offer.id!=NoTarget);
        ObserveTarget(canUse?offer.id:NoTarget);
        const auto vehicle=offer.vehicleEntry?offer.id:offer.RecentVehicle(now);
        if(!allowUse || vehicle!=waitingVehicle) waitingVehicle=NoTarget;
        if(!canClimb && waitingVehicle==NoTarget) pending=false;
        // The native selector can momentarily pass over the car's plain body.
        // Only the same, newly confirmed seat can finish this squeeze.
        const bool vehicleReturned=pending && waitingVehicle!=NoTarget && offer.vehicleEntry
            && offer.id==waitingVehicle && now-started<=WindowMs;
        if(pressed || vehicleReturned || (canClimb && held && Moved(now,palm))) {
            const auto surface=canClimb?probe():GripSurface::None;
            if(surface==GripSurface::Climb) {
                pending=false;
                return surface;
            }
            if(canUse && (pressed || vehicleReturned)
                && (surface==GripSurface::Use || offer.vehicleEntry || !canClimb || !monitored)) {
                pending=false;
                return GripSurface::Use;
            }
            if(pressed) {
                pending=false;
                const auto retry=allowUse && offer.id==NoTarget?vehicle:NoTarget;
                if(canClimb || retry!=NoTarget) {
                    Begin(now,palm,canUse?offer.id:NoTarget);
                    waitingVehicle=retry;
                }
            }
        }
        return Finish(now,held) && canUse?GripSurface::Use:GripSurface::None;
    }
};

struct GripContacts {
    float use=std::numeric_limits<float>::infinity();
    float climb=std::numeric_limits<float>::infinity();
    tracking::Vec3 climbPoint{};
    void Add(GripSurface surface,float distance) {
        if(!std::isfinite(distance) || distance<0) return;
        if(surface==GripSurface::Use && distance<use) use=distance;
        if(surface==GripSurface::Climb && distance<climb) climb=distance;
    }
    void AddNearbyUsePoint(tracking::Vec3 hand,tracking::Vec3 hit,tracking::Vec3 point) {
        // A door or mounted item can have a separate collision mesh. Only a
        // hit near its authored point counts as contact with that offer.
        const auto offset=tracking::Subtract(hit,point);
        if(tracking::DotProduct(offset,offset)<.15f*.15f) {
            const auto reach=tracking::Subtract(hand,point);
            Add(GripSurface::Use,std::sqrt(tracking::DotProduct(reach,reach)));
        }
    }
    void AddHit(tracking::Vec3 hand,tracking::Vec3 hit,bool climbable,bool selectedUseEntity,
                const tracking::Vec3* usePoint) {
        const auto reach=tracking::Subtract(hand,hit);
        const float distance=std::sqrt(tracking::DotProduct(reach,reach));
        if(!std::isfinite(distance)) return;
        const bool located=usePoint && std::isfinite(usePoint->x) && std::isfinite(usePoint->y)
            && std::isfinite(usePoint->z);
        if(selectedUseEntity && !climbable) {
            Add(GripSurface::Use,distance);
            return;
        }
        // A handle and the surrounding building can have the same native ID.
        if(located) AddNearbyUsePoint(hand,hit,*usePoint);
        if(climbable && distance<climb) {climb=distance;climbPoint=hit;}
    }
    GripSurface Nearest() const {
        // Only a contact with the selected object or its authored use point
        // contributes a use distance. Its supporting wall can be closer.
        if(std::isfinite(use)) return GripSurface::Use;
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
