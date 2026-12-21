#pragma once
#include "vehicle_hands.h"

namespace fc2vr::tracking {
// The driving eye lives in the car. The renderer owns the car's motion.
// Camera-bone samples provide the local draw animation and the hand anchor.
class DriverSeatView {
    uintptr_t vehicle=0;
    BodyOwner rig{};
    std::array<double,3> eye{};
    float localYaw=0;
    bool calibrated=false;
    struct CameraBias {Vec3 position{};float yaw=0;};
    CameraBias bias[2]{}; // observed render camera relative to the bone, holstered/drawn

    static bool HasYaw(Vec3 forward) {
        const float length=std::hypot(forward.x,forward.y);
        return std::isfinite(length) && length>1e-4f;
    }
    static Vec3 Rotate(Vec3 v,float c,float s) {
        return {c*v.x-s*v.y,s*v.x+c*v.y,v.z};
    }
    static Vec3 Forward(const std::array<float,16>& root) {return {root[4],root[5],root[6]};}
    static float Yaw(Vec3 f) {return std::atan2(f.y,f.x);}
    bool CaptureView(const GameBasis& view,const BodyPose& seat) {
        if(!HasYaw(Forward(seat.root)) || !HasYaw(view.F)) return false;
        localYaw=Yaw(view.F)-Yaw(Forward(seat.root));
        return LocalSeatEye(view.P,seat.root.data(),eye);
    }
    bool Current(const BodyPose& p,double now) const {
        return p.nativeView.driverSeat==vehicle && OwnerFor(p,now).Matches(rig.skeleton,rig.graphics);
    }
public:
    bool Update(uintptr_t driver,bool animating,const BodyPoses& body,const BodyPose& matched,
                double now,Vec3 native,GameBasis& view,BodyAnchor& anchor) {
        const auto owner=OwnerFor(body.latest,now);
        if(!driver || driver!=vehicle || !rig.Matches(owner.skeleton,owner.graphics)) {
            *this={};vehicle=driver;rig=owner;
        }
        if(!driver || !Current(body.latest,now) || !HasYaw(view.F)) return false;
        const bool exact=Current(matched,now);
        if(!animating && !body.latest.nativeView.driverSidearmAnimation &&
            !(exact && matched.nativeView.driverSidearmAnimation)) {
            if(exact) calibrated=CaptureView(view,matched);
            else if(!calibrated && Current(body.previous,now) && !body.previous.nativeView.driverSidearmAnimation
                && body.previous.root==body.latest.root) calibrated=CaptureView(view,body.latest);
            return false;
        }
        if(!calibrated) return false;

        const BodyPose* seat=&matched;
        bool parked=false;
        if(!exact) {
            // Read the local animation nearest the drawn scene. Its world
            // translation is never substituted for the render camera's.
            const BodyPose* samples[]={&body.latest,&body.previous,&body.older[0],&body.older[1],
                &body.older[2],&body.older[3],&body.older[4],&body.older[5]};
            seat=&body.latest;
            float best=INFINITY;
            parked=Current(body.previous,now);
            for(const auto* sample:samples) {
                if(!Current(*sample,now)) continue;
                parked=parked && sample->root==body.latest.root;
                if(sample->nativeView.driverSidearmAnimation!=body.latest.nativeView.driverSidearmAnimation) continue;
                const auto d=Subtract(sample->camera,native);
                const float error=DotProduct(d,d);
                if(error<best) {best=error;seat=sample;}
            }
            // A cut or teleport away from this entire seat history cannot
            // supply a render-time anchor, even if the same rig is still loaded.
            if(!(best<1.5f*1.5f)) return false;
        }
        auto root=seat->root;
        if(!HasYaw(Forward(root))) return false;
        auto& cameraBias=bias[seat->nativeView.driverSidearmAnimation?1:0];
        const auto boneForward=seat->nativeView.driverCameraForward;
        CameraBias observation=cameraBias;
        if(HasYaw(boneForward)) {
            const float boneYaw=Yaw(boneForward),c=std::cos(boneYaw),s=std::sin(boneYaw);
            if(exact || parked) {
                observation.position=Rotate(Subtract(native,seat->camera),c,-s);
                observation.yaw=Yaw(view.F)-boneYaw;
            } else {
                // Carry the eye AND the root used by the hand IK to render
                // time, rotating about the sampled camera, never world zero.
                const auto source=Add(seat->camera,Rotate(cameraBias.position,c,s));
                const float turn=Yaw(view.F)-boneYaw-cameraBias.yaw;
                const float ct=std::cos(turn),st=std::sin(turn);
                for(int row=0;row<4;++row) {
                    float* axis=root.data()+4*row;
                    Vec3 v{axis[0],axis[1],axis[2]};
                    v=row==3?Add(native,Rotate(Subtract(v,source),ct,st)):Rotate(v,ct,st);
                    axis[0]=v.x;axis[1]=v.y;axis[2]=v.z;
                }
            }
        } else if(!exact && !parked) return false;
        const auto target=WorldSeatEye(eye,root.data());
        const auto difference=Subtract(target,native);
        if(!(DotProduct(difference,difference)<.75f*.75f)) return false;
        if(exact || parked) cameraBias=observation;
        const float yaw=Yaw(Forward(root))+localYaw;
        view.F={std::cos(yaw),std::sin(yaw),0};
        view.R={view.F.y,-view.F.x,0};
        view.P=target;
        anchor=AnchorFor(*seat,true,true);
        anchor.transform=root;
        anchor.position={root[12],root[13],root[14]};
        anchor.driverSeatEye=true;
        return true;
    }
};

// The quad can return a different look offset when the weapon camera
// takes over. Bound only changes relative to the rider's heading, before
// applying XR head rotation. Neither chassis rotation nor travel is filtered.
class QuadSidearmHeading {
    uintptr_t vehicle=0;
    BodyOwner owner{};
    double last=0,settleUntil=0;
    float offset=0;
    bool active=false,settling=false;
public:
    void Update(uintptr_t quad,bool drawing,const BodyPose& seat,double now,GameBasis& view) {
        const auto current=OwnerFor(seat,now);
        const auto& m=seat.root;
        if(!quad || quad!=seat.nativeView.driverSeat || !current.skeleton ||
            !(std::hypot(m[4],m[5])>.01f) || !(std::hypot(view.F.x,view.F.y)>.01f)) {
            *this={};return;
        }
        const float axis=std::atan2(m[5],m[4]);
        const float local=std::atan2(view.F.y,view.F.x)-axis;
        const double step=now-last;
        if(quad!=vehicle || !owner.Matches(current.skeleton,current.graphics) || step<0 || step>150) {
            offset=local;settleUntil=0;settling=false;
        } else {
            if(drawing!=active) settleUntil=now+400;
            const float delta=std::remainder(local-offset,6.28318531f);
            // Reject a different camera's sustained look offset while armed.
            // Ease small differences and the return to driving without ever
            // snapping a residual back at the end of the handoff.
            const float limit=.0018f*float(std::clamp(step,1.,24.));
            settling=(drawing || now<settleUntil || settling) && std::fabs(delta)>limit;
            if(settling) {
                if(!drawing || std::fabs(delta)<.14f) offset+=std::copysign(limit,delta);
                view.F={std::cos(axis+offset),std::sin(axis+offset),0};
                view.R={view.F.y,-view.F.x,0};
            } else offset=local;
        }
        last=now;active=drawing;vehicle=quad;owner=current;
    }
};
}
