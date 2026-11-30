#pragma once
#include "pose_frame.h"
#include <algorithm>
#include "shoulder_frame.h"

namespace fc2vr::tracking {
// Locomotion follows translation of the neck, not the eyes' arc around it.
// Calibrate in raw XR LOCAL at recenter, then express the corrected point as
// an eye-equivalent position for the existing reference/acknowledgement ledger.
// Never replace the rendered head pose with this movement-only point.
class RoomScalePivot {
    Vec3 recenterOffset{};bool valid=false;
public:
    bool Calibrate(Vec3 forward,Vec3 up) {
        valid=shoulder::NeckOffset(forward,up,1,recenterOffset);return valid;
    }
    bool MovementPoint(Vec3 eyes,Vec3 forward,Vec3 up,Vec3& out) const {
        Vec3 offset;
        if(!valid || !shoulder::Finite(eyes) || !shoulder::NeckOffset(forward,up,1,offset))return false;
        out=Add(eyes,Subtract(offset,recenterOffset));return shoulder::Finite(out);
    }
};
// Keep forward leaning allowance, with tighter rear and lateral bounds on the
// neck's translation. Neck rotation is removed separately. The caller
// still limits speed and collision-tests every requested body move. Inputs are
// world directions/offsets (Dunia Z up), not camera positions or stick intent.
inline float RoomScaleLeash(Vec3 offset, Vec3 headForward, float leash, float backLeash=.02f, float sideLeash=.01f) {
    // Invalid configuration/direction keeps the ordinary leash; do not infer a
    // rear direction while looking almost vertically or from a stale pose.
    if (!std::isfinite(leash) || leash<0 || !std::isfinite(backLeash) || backLeash<0
        || !std::isfinite(sideLeash) || sideLeash<0) return leash;
    const float distance2=offset.x*offset.x+offset.y*offset.y;
    const float forward2=headForward.x*headForward.x+headForward.y*headForward.y;
    if (!std::isfinite(distance2) || !std::isfinite(forward2) || distance2<1e-12f || forward2<.04f) return leash;
    const float norm=std::sqrt(forward2),distance=std::sqrt(distance2);
    const float rear=-(offset.x*headForward.x+offset.y*headForward.y)/norm;
    const float side=std::fabs(offset.x*headForward.y-offset.y*headForward.x)/norm;
    const float limit=backLeash<leash?backLeash:leash;
    float result=leash;
    if(rear>limit) result=std::min(result,limit*distance/rear);
    if(side>sideLeash) result=std::min(result,sideLeash*distance/side);
    // Intersect the radial circle with rear/side planes. The move stays in the
    // requested direction and remains bounded by native speed/collision checks.
    return result;
}

struct RoomScaleHit {
    float distance;
    Vec3 normal{};
};

// Try the direct path first. At a wall, preserve the component along it,
// with a fresh clearance check for that direction and the same speed budget.
template<class Probe>
Vec3 RoomScaleStep(Vec3 direction,float distance,float clearance,Probe&& probe) {
    constexpr float minimumStep=.0005f;
    const auto available=[&](const RoomScaleHit& hit,float limit) {
        return std::clamp(hit.distance-clearance,0.f,limit);
    };
    if(!(distance>=minimumStep) || !(clearance>=0) || !std::isfinite(distance+clearance)) return {};
    const auto hit=probe(direction,distance+clearance);
    const float direct=available(hit,distance);
    if(direct>=minimumStep) return Scale(direction,direct);
    const float normalLength=std::hypot(hit.normal.x,hit.normal.y);
    if(!(normalLength>.5f) || !std::isfinite(normalLength) || !(std::fabs(hit.normal.z)<=.5f*normalLength)) return {};
    const Vec3 normal{hit.normal.x/normalLength,hit.normal.y/normalLength,0};
    const Vec3 along=Subtract(direction,Scale(normal,DotProduct(direction,normal)));
    const float fraction=std::hypot(along.x,along.y);
    if(!(fraction*distance>=minimumStep)) return {};
    const Vec3 tangent=Scale(along,1.f/fraction);
    const float want=distance*fraction;
    const float slide=available(probe(tangent,want+clearance),want);
    return slide>=minimumStep?Scale(tangent,slide):Vec3{};
}

inline Vec3 RoomScaleResolvedMove(Vec3 before,Vec3 after) {
    const auto delta=Subtract(after,before);
    return std::isfinite(delta.x) && std::isfinite(delta.y) ? Vec3{delta.x,delta.y,0} : Vec3{};
}

// Caller serializes this ledger. Totals are recentered tracking coordinates in
// game units, not world axes: a delayed acknowledgement must survive stick yaw.
class RoomScaleLedger {
    Vec3 total{},taken{},offset{},acknowledged{};
    GameBasis basis{};
    std::uint64_t epoch=1;
    bool valid=false;
public:
    std::uint64_t Epoch() const { return epoch; }
    Vec3 Total() const { return total; }
    void Reset() { total=taken=offset=acknowledged={};valid=false;++epoch; }
    void Request(Vec3 worldOffset, const GameBasis& game, Vec3 applied, std::uint64_t generation, bool enabled) {
        if(generation!=epoch) return;
        valid=enabled;offset=worldOffset;basis=game;acknowledged=applied;
    }
    Vec3 Remaining() const {
        return valid ? Subtract(offset,basis.Direction(Subtract(total,acknowledged))) : Vec3{};
    }
    // Use the basis of the request which produced the collision-tested move.
    // A newer render request may have arrived while the native move ran.
    GameBasis RequestBasis() const { return basis; }
    void Commit(Vec3 worldMove, const GameBasis& request, std::uint64_t generation) {
        if(generation==epoch) total=Add(total,request.ReferenceDirection(worldMove));
    }
    Vec3 Take(std::uint64_t generation) {
        if(generation!=epoch) return {};
        const Vec3 delta=Subtract(total,taken);taken=total;return delta;
    }
};
}
