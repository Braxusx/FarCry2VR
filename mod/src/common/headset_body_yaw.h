#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include "pose_frame.h"

// Physical head yaw is transferred to the native pawn, then removed from the
// render basis. Both the head and controllers continue using the same basis.
namespace fc2vr::body_yaw {
constexpr float Pi = 3.14159265358979323846f;
inline float Wrap(float a) {
    if (!std::isfinite(a)) return 0;
    a = std::remainder(a, 2 * Pi);
    return a;
}
inline bool HeadYaw(float x, float z, float& yaw) {
    const float n = x*x + z*z;
    if (!std::isfinite(n) || n < 0.04f) return false;
    yaw = std::atan2(-x, -z); // XR +Y yaw, native world +Z yaw
    return std::isfinite(yaw);
}
// A corroborated turn of both low, relaxed hands is a body-turn cue. A single
// reaching hand, controller orientation, or an asymmetric resting pose is not.
inline bool RelaxedHands(tracking::Vec3 head,tracking::Vec3 left,tracking::Vec3 right,
                         float& spanYaw,float& leftYaw,float& rightYaw) {
    const auto l=tracking::Subtract(left,head),r=tracking::Subtract(right,head);
    const auto span=tracking::Subtract(r,l),mid=tracking::Scale(tracking::Add(l,r),.5f);
    for(auto v:{l,r}) if(!std::isfinite(v.x)||!std::isfinite(v.y)||!std::isfinite(v.z)) return false;
    const float width=span.x*span.x+span.z*span.z;
    if(l.y>-.35f || r.y>-.35f || l.y< -1.1f || r.y< -1.1f || std::fabs(span.y)>.25f
        || width<.0625f || width>.81f || mid.x*mid.x+mid.z*mid.z>.1225f
        || l.x*l.x+l.z*l.z<.0144f || r.x*r.x+r.z*r.z<.0144f) return false;
    spanYaw=std::atan2(-span.z,span.x);
    leftYaw=std::atan2(-l.z,l.x);rightYaw=std::atan2(-r.z,r.x);
    return true;
}
inline tracking::Vec3 RotateForward(tracking::Vec3 reference,float transferred) {
    const float c=std::cos(transferred),s=std::sin(transferred);
    return {c*reference.x+s*reference.z,0,-s*reference.x+c*reference.z};
}
inline bool StickToHead(float& x,float& y,tracking::Vec3 head,tracking::Vec3 body) {
    const float headLength=std::hypot(head.x,head.z),bodyLength=std::hypot(body.x,body.z);
    if(!(headLength>=.2f && bodyLength>=.5f) || !std::isfinite(headLength*bodyLength)) return false;
    const float scale=1.f/(headLength*bodyLength);
    const float sine=(head.z*body.x-head.x*body.z)*scale;
    const float cosine=(head.x*body.x+head.z*body.z)*scale;
    const float strafe=x*cosine+y*sine;
    y=y*cosine-x*sine;
    x=strafe;
    return true;
}
inline tracking::Vec3 TorsoForward(bool native,float transferred,const float* head) {
    if(native && std::isfinite(transferred)) return RotateForward({0,0,-1},transferred);
    float yaw=0;
    return HeadYaw(head[0],head[2],yaw)?tracking::Vec3{-std::sin(yaw),0,-std::cos(yaw)}:tracking::Vec3{0,0,-1};
}
struct Sample {
    std::uintptr_t owner = 0;
    std::uint64_t reference = 0, sequence = 0, receivedMs = 0;
    float headYaw = 0;
    bool tracked = false, onFoot = false;
    bool relaxed = false;
    float headUp = 0;
    bool handsRelaxed=false;
    float handsYaw=0,leftYaw=0,rightYaw=0;
};
struct State {
    std::uintptr_t owner = 0;
    std::uint64_t reference = 1, consumed = 0;
    float transferred = 0, cameraBodyOffset = 0;
    bool calibrated = false, refused = false;
    std::uint64_t lastSampleMs=0;
    bool deepLook=false,following=false;
    bool handsValid=false;
    float target=0,anchorHead=0,anchorHands=0,anchorLeft=0,anchorRight=0,anchorBody=0,window=0;
    void Anchor(const Sample& s) {
        anchorHead=s.headYaw;anchorHands=s.handsYaw;anchorLeft=s.leftYaw;anchorRight=s.rightYaw;
        anchorBody=target;window=0;handsValid=true;
    }
    void Reset() {
        ++reference; consumed = 0; transferred = 0;
        calibrated = false; refused = false;
        lastSampleMs=0;deepLook=following=false;
        handsValid=false;target=0;window=0;
    }
    void Owner(std::uintptr_t value) {
        if (owner != value) { owner = value; Reset(); }
    }
    bool Render(float camera, float native, bool nativeValid, float& corrected) {
        if (!std::isfinite(camera)) return false;
        if (nativeValid && std::isfinite(native)) {
            if (!calibrated) { cameraBodyOffset = Wrap(camera-native); calibrated = true; }
            // Use the same native heading that receives the body transfer.
            // The animated game camera can still be one simulation step old.
            corrected = Wrap(native + cameraBodyOffset - transferred);
        } else corrected = Wrap(camera - transferred); // menus/vehicles retain compensation
        return true;
    }
    bool Current(const Sample& s, std::uint64_t now) const {
        return owner && s.owner==owner && s.reference==reference && calibrated && !refused
            && s.sequence && s.tracked && s.onFoot && std::isfinite(s.headYaw)
            && now>=s.receivedMs && now-s.receivedMs<=100;
    }
    float Plan(const Sample& s, std::uint64_t now) {
        if (!Current(s,now) || s.sequence<=consumed) return 0;
        consumed = s.sequence;
        const float error = Wrap(s.headYaw-transferred);
        if(s.relaxed) {
            if(!std::isfinite(s.headUp)) return 0;
            const auto elapsed=lastSampleMs && s.receivedMs>=lastSampleMs?s.receivedMs-lastSampleMs:0;
            const bool gap=lastSampleMs && (s.receivedMs<lastSampleMs || elapsed>250);
            if(lastSampleMs && s.receivedMs==lastSampleMs) return 0;
            lastSampleMs=s.receivedMs;
            if(std::fabs(s.headUp)>=0.574f) deepLook=true; // 35 degrees
            else if(std::fabs(s.headUp)<=0.423f) deepLook=false; // 25 degrees
            if(gap) {following=handsValid=false;target=transferred;return 0;}
            // A level gaze owns heading again. Retire the bent-head turn
            // history so it cannot pull the native body off the new heading.
            if(std::fabs(s.headUp)<=0.423f) {
                target=s.headYaw;
                following=handsValid=false;
                return std::fabs(error)<1e-6f?0:std::clamp(error,-Pi/4,Pi/4);
            }
            const float dt=elapsed?float(elapsed>50?50:elapsed)*.001f:1.f/90;
            const bool hands=s.handsRelaxed && std::isfinite(s.handsYaw) && std::isfinite(s.leftYaw) && std::isfinite(s.rightYaw);
            bool common=false;
            if(hands) {
                if(!handsValid) Anchor(s);
                window+=dt;
                const float h=Wrap(s.headYaw-anchorHead),a=Wrap(s.handsYaw-anchorHands);
                const float l=Wrap(s.leftYaw-anchorLeft),r=Wrap(s.rightYaw-anchorRight);
                const float tolerance=.75f*Pi/180+.25f*std::fabs(h),minimum=.7f*Pi/180;
                common=std::fabs(h)>minimum && std::fabs(a)>minimum && std::fabs(l)>minimum && std::fabs(r)>minimum
                    && h*a>0 && h*l>0 && h*r>0 && std::fabs(Wrap(h-a))<tolerance
                    && std::fabs(Wrap(h-l))<tolerance && std::fabs(Wrap(h-r))<tolerance && std::fabs(a)<Pi/4;
                if(common) {target=Wrap(anchorBody+a);following=false;}
                if(window>=.2f) Anchor(s);
            } else handsValid=false;
            const float freedom=(deepLook?60.f:35.f)*Pi/180;
            const float targetError=Wrap(s.headYaw-target);
            if(!common && std::fabs(targetError)>freedom) following=true;
            if(following) {
                if(deepLook) {
                    if(std::fabs(targetError)>freedom) target=Wrap(s.headYaw-std::copysign(freedom,targetError));
                    following=false;
                } else {
                    target=s.headYaw;
                    if(std::fabs(error)<Pi/180) following=false;
                }
                if(hands) Anchor(s);
            }
            if(std::fabs(Wrap(target-transferred))<.0005f) return 0;
            const float step=Wrap(target-transferred)*(1-std::exp(-16*dt)),limit=Pi*dt;
            return step < -limit?-limit:step>limit?limit:step;
        }
        lastSampleMs=0;deepLook=following=handsValid=false;target=s.headYaw;
        if (std::fabs(error) < 0.001f) return 0;
        const float limit = Pi / 4;
        return error < -limit ? -limit : error > limit ? limit : error;
    }
    // The render thread can reach this tracked frame before or after the native
    // body tick. Use the same shoulder heading in either order, while leaving
    // native ownership, relaxed-look history and the consumed sequence intact.
    float PresentationYaw(const Sample& s,std::uint64_t now,float fallback) const {
        if(!Current(s,now) || s.sequence<consumed) return fallback;
        if(s.sequence==consumed) return transferred;
        State preview=*this;
        return Wrap(transferred+preview.Plan(s,now));
    }
    void Commit(float observedDelta) { transferred = Wrap(transferred + observedDelta); }
};
} // namespace fc2vr::body_yaw
