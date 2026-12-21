#pragma once
#include "vehicle_repair_stroke.h"
#include <algorithm>
#include <cmath>

namespace fc2vr::vehicle_repair {
inline Point operator+(Point a, Point b) { return {a.x+b.x,a.y+b.y,a.z+b.z}; }
inline Point operator-(Point a, Point b) { return {a.x-b.x,a.y-b.y,a.z-b.z}; }
inline Point operator*(Point a, float s) { return {a.x*s,a.y*s,a.z*s}; }
inline float Dot(Point a, Point b) { return a.x*b.x+a.y*b.y+a.z*b.z; }
inline Point Cross(Point a, Point b) { return {a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x}; }
inline bool Near(Point a, Point b, float radius) { return Dot(a-b,a-b)<=radius*radius; }

struct Rig {
    Point socket{}, hinge{}, right{}, forward{}, up{};
    bool valid=false;
    const Profile* profile=&Profiles[0];
    Point SocketNormal() const { return profile->grilleSocket?forward:up; }
    Point DriveDirection() const { return profile->grilleSocket?up*(-1.f):forward; }
};
// Hornet's Nest has a deck trigger and no vehicle health component.
// Fit a socket extension once at pickup. Moving the head must not move the bit.
inline constexpr Profile Barge{"Barge",0,{},-1,{},{},0,0,0,0};
inline Rig HatchRig(Point pivot,Point x,Point y,Point eye) {
    const Point hub=pivot+y*.70f-x*.12f;
    const Point toEye{eye.x-hub.x,eye.y-hub.y,0};
    const float length=std::hypot(toEye.x,toEye.y);
    if(!(length>.05f && length<2.f && eye.z>hub.z && eye.z-hub.z<3.f)
        || !(std::fabs(Dot(x,x)-1)<.05f && std::fabs(Dot(y,y)-1)<.05f && Cross(x,y).z>.96f)) return {};
    const Point forward=toEye*(1.f/length);
    // Keep the base over the opening, on the near side when approached off-centre.
    const Point base=hub+forward*std::clamp(length-.79f,-.16f,.32f);
    const float height=std::clamp(eye.z-base.z-.82f,.04f,.98f);
    return {base+Point{0,0,height},pivot-Point{0,0,.18f},{forward.y,-forward.x,0},forward,{0,0,1},true,&Barge};
}
inline bool NeedsRepair(float current,float maximum,int status) {
    return std::isfinite(current) && std::isfinite(maximum) && maximum>0.f
        && status>=1 && status<=3 && current<maximum*.9999f;
}

// Only run after the game has offered repair. Scripted interactions can use
// the same action name without using the vehicle's health pool.
enum class Offer { Native, Manual, Hidden };
template<class CheckDamage>
inline Offer ClassifyOffer(const Profile* profile, CheckDamage damaged) {
    if(!profile) return Offer::Native;
    return damaged() ? Offer::Manual : Offer::Hidden;
}

struct Approach {
    Point bumper{},outward{},right{};
    float reach=0,halfWidth=0;
    bool valid=false;
    static Approach At(const Rig& rig,Point feet,Point headDirection) {
        if(rig.profile->ExposedEngine()) {
            // Standing on the moving deck needs neither bumper assistance nor a body nudge.
            const bool withinReach=rig.valid && Near(feet,rig.socket,2.35f);
            return {rig.socket,rig.forward,rig.right,0,0,withinReach};
        }
        const Point bumper=rig.hinge+rig.forward*rig.profile->bumperFromHinge;
        const float flat=std::hypot(rig.forward.x,rig.forward.y);
        if(!rig.valid || flat<.95f) return {};
        const Point outward{rig.forward.x/flat,rig.forward.y/flat,0};
        const Point right{outward.y,-outward.x,0};
        const float gap=Dot(feet-bumper,outward),side=std::fabs(Dot(feet-bumper,right));
        const float width=rig.profile->halfWidth+.09f;
        const float height=rig.profile->maxBumperHeight;
        if(!(gap>-.08f && gap<.86f && side<width && feet.z<bumper.z+.10f && bumper.z-feet.z<height)) return {};
        const float weight=std::clamp((.86f-gap)/.50f,0.f,1.f)*std::clamp((width-side)/.24f,0.f,1.f);
        const float facing=std::clamp((-Dot(headDirection,outward)-.12f)/.42f,0.f,1.f);
        return {bumper,outward,right,.30f*weight*weight*(3.f-2.f*weight)*facing,width,true};
    }
    float LimitStep(Point feet,Point direction,float step) const {
        if(!valid || halfWidth<=0) return step;
        const float inward=-Dot(direction,outward);
        const float edge=std::fabs(Dot(feet+direction*step-bumper,right));
        if(inward<=0.f || edge>=halfWidth) return step;
        return std::min(step,std::max(0.f,(Dot(feet-bumper,outward)-.30f)/inward));
    }
};
struct Hand {
    Point position{}, down{}, forward{};
    bool valid=false, downGrip=false, grabIntent=false;
    float lift=0; // tracked height without camera or locomotion translation
    Point trackedOffset{};
};
inline Point AlignedRatchetForward(Point down,Point forward,Point authoredPalm) {
    // Turn about the bit axis until the native palm points along the tracked
    // controller. Keep that correction bounded and preserve the angle of the bit.
    const float angle=std::clamp(std::atan2(-authoredPalm.y,authoredPalm.z),-.61f,.61f);
    return forward*std::cos(angle)+Cross(forward,down)*std::sin(angle);
}
class GripWindow {
public:
    bool Sample(bool down,bool pressed,std::uint64_t now) {
        if (!down) until_=0;
        else if (pressed) until_=now+240;
        return down && now<until_;
    }
    void Consume() { until_=0; }
private:
    std::uint64_t until_=0;
};
struct ToolPose { Point tip{}, handle{}, x{}, y{}, z{}; };
struct Update {
    bool opened=false, seated=false, stroke=false, removed=false, closed=false, released=false;
    bool ratchetReturn=false;
    int grabbed=-1, feedbackHand=1;
};

class Repair {
public:
    static constexpr float HoodOpen=1.03f;
    static constexpr float HoodTravel=.34f;
    bool Active() const { return toolOut_ || hoodHand_>=0 || angle_>0 || targetAngle_>0; }
    float HoodAngle() const { return angle_; }
    void TakeExposedTool() { toolOut_=true;canSeat_=false; }
    bool ToolOut() const { return toolOut_; }
    bool Seated() const { return seated_; }
    bool HoldingSocket() const { return seated_ && holdingSocket_; }
    bool Finished() const { return finished_; }
    void Finish() { finished_=true;armed_=false; }
    ToolPose Pose() const { return tool_; }
    void Suspend() {
        hoodHand_=-1;
        targetAngle_=angle_;
        armed_=holdingSocket_=false;
        withdrawSeconds_=0;
    }
    static ToolPose HeldPose(const Hand& hand) {
        return {hand.position+hand.down*TipX+hand.forward*GripZ,hand.position,
            hand.down,Cross(hand.forward,hand.down),hand.forward};
    }
    static bool AtHood(const Rig& rig, Point hand, float angle) {
        if(rig.profile->ExposedEngine()) return false;
        const Point relative=hand-Edge(rig,angle);
        const float fore=Dot(relative,rig.forward);
        const float frontOverhang=std::max(0.f,rig.profile->bumperFromHinge-rig.profile->hoodLength-.03f);
        const float forwardReach=.36f+.16f*angle/HoodOpen+frontOverhang;
        const float height=Dot(relative,rig.up);
        const float below=.30f+(rig.profile->openReachBelow-.30f)*angle/HoodOpen;
        return std::fabs(Dot(relative,rig.right))<rig.profile->halfWidth && fore>-.23f && fore<forwardReach
            && height> -below && height<.30f;
    }
    Update Sample(const Rig& rig,const Hand (&hands)[2],float dt,bool hoodPublished=true) {
        Update out;
        if (!rig.valid) { *this={}; return out; }
        const float follow=1.f-std::exp(-std::clamp(dt,0.f,.045f)/.048f);
        if (hoodHand_>=0 && (!hands[hoodHand_].valid || !hands[hoodHand_].downGrip)) {
            hoodHand_=-1;
            if (targetAngle_<HoodOpen-.015f && !(toolOut_ && targetAngle_<=.015f)) targetAngle_=angle_;
            out.released=true;
        }
        if (!rig.profile->ExposedEngine() && hoodHand_<0 && !seated_) {
            for (int h=0;h<2;++h) {
                if (!hands[h].valid || !hands[h].grabIntent || !AtHood(rig,hands[h].position,angle_)) continue;
                // The prop holds the hood open through repair. Close with
                // a separate left-hand pull after withdrawing the tool.
                if (toolOut_ && (h!=0 || !finished_)) continue;
                hoodHand_=out.grabbed=h;
                heightAtGrab_=hands[h].lift;
                angleAtGrab_=angle_;
                break;
            }
        }
        if (hoodHand_>=0) {
            out.feedbackHand=hoodHand_;
            const float travel=hands[hoodHand_].lift-heightAtGrab_;
            constexpr float releaseProp=.07f;
            const float motion=toolOut_ ? std::min(0.f,travel+releaseProp)*HoodTravel/(HoodTravel-releaseProp) : travel;
            targetAngle_=std::clamp(angleAtGrab_+motion*HoodOpen/HoodTravel,0.f,HoodOpen);
        }
        angle_+=(targetAngle_-angle_)*follow;
        if (std::fabs(targetAngle_-angle_)<.012f) angle_=targetAngle_;
        if (angle_>=HoodOpen-.035f && targetAngle_>=HoodOpen-.015f && !toolOut_) {
            angle_=targetAngle_=HoodOpen;
            toolOut_=out.opened=true;
            hoodHand_=-1;
        }
        if (!rig.profile->ExposedEngine() && toolOut_ && targetAngle_<=.015f && angle_<=.025f) {
            out.closed=true;
            *this={};
            return out;
        }

        const Hand& hand=hands[1];
        if (!toolOut_ || !hoodPublished || !hand.valid) {
            holdingSocket_=armed_=false;
            withdrawSeconds_=0;
            return out;
        }
        const auto normal=rig.SocketNormal();
        const auto direction=rig.DriveDirection();
        const Point center=rig.socket+normal*TipX;
        const Point lever=hand.position-center;
        const float depth=Dot(lever,normal),along=Dot(lever,direction),side=Dot(lever,rig.right);
        const float requested=Arc(side,along);
        const float tracked=rig.profile->grilleSocket?Dot(hand.trackedOffset,normal):hand.lift;
        if (!seated_) {
            tool_=HeldPose(hand);
            if (!Near(tool_.tip,rig.socket,.145f)) canSeat_=true;
            const auto target=SocketPose(rig,requested);
            if (hoodHand_<0 && hand.downGrip && !out.opened && !finished_ && canSeat_
                && Near(hand.position,target.handle,.18f) && Near(tool_.tip,rig.socket,.145f)
                && Dot(tool_.x,normal)<-.60f && Dot(tool_.z,target.z)>.55f) {
                canSeat_=false;
                seated_=out.seated=true;
                awaitRelease_=true;
                holdingSocket_=false;
                seatTrack_=tracked;
                leverAngle_=requested;
                tool_=target;
            }
            return out;
        }
        tool_=SocketPose(rig,leverAngle_);
        if (!hand.downGrip) {
            awaitRelease_=false;
            holdingSocket_=armed_=false;
            withdrawSeconds_=0;
            return out;
        }
        if (awaitRelease_) return out;
        if (!holdingSocket_ && Near(hand.position,tool_.handle,.17f)) {
            holdingSocket_=true;
            seatTrack_=tracked;
        }
        if (!holdingSocket_) return out;
        // Release, a camera shift and an out-of-plane sweep leave the bit seated.
        const float pull=finished_?.10f:.13f;
        withdrawSeconds_=depth>.10f && tracked-seatTrack_>pull ? withdrawSeconds_+dt : 0.f;
        if (withdrawSeconds_>=.055f) {
            seated_=holdingSocket_=armed_=false;
            withdrawSeconds_=0;
            out.removed=true;
            tool_=HeldPose(hand);
            return out;
        }
        if (finished_) return out;
        const float radius=std::hypot(along,side);
        if (std::fabs(depth)>.15f || along<-.14f || side>.14f || radius<.15f || radius>.49f) {
            armed_=false;
            return out;
        }
        leverAngle_+=(requested-leverAngle_)*follow;
        tool_=SocketPose(rig,leverAngle_);
        if (requested>=RatchetReturnAngle && !armed_) {
            armed_=true;
            out.ratchetReturn=true;
        }
        if (armed_ && requested<=RatchetDriveAngle) {
            armed_=false;
            out.stroke=true;
        }
        return out;
    }

private:
    static constexpr float RadiansPerDegree=.01745329252f;
    static constexpr float RatchetReturnAngle=35.f*RadiansPerDegree;
    static constexpr float RatchetDriveAngle=17.f*RadiansPerDegree;
    static constexpr float TipX=.155f, GripZ=.30f;
    static Point Edge(const Rig& rig,float angle) {
        const float fore=rig.profile->hoodLength;
        constexpr float height=-.08f;
        const float c=std::cos(angle),s=std::sin(angle);
        return rig.hinge+rig.forward*(fore*c-height*s)+rig.up*(fore*s+height*c);
    }
    static float Arc(float side,float along) {
        // Viewed from the bumper, the player's right is vehicle-local -X.
        return std::atan2(std::max(0.f,-side),std::max(.001f,along));
    }
    static ToolPose SocketPose(const Rig& rig,float angle) {
        const Point x=rig.SocketNormal()*(-1.f);
        const Point z=rig.DriveDirection()*(-std::cos(angle))+rig.right*std::sin(angle);
        return {rig.socket,rig.socket-x*TipX-z*GripZ,x,Cross(z,x),z};
    }

    int hoodHand_=-1;
    float angle_=0,targetAngle_=0,angleAtGrab_=0,heightAtGrab_=0,leverAngle_=0;
    float seatTrack_=0,withdrawSeconds_=0;
    bool toolOut_=false,seated_=false,holdingSocket_=false,armed_=false,finished_=false,canSeat_=true,awaitRelease_=false;
    ToolPose tool_{};
};
}
