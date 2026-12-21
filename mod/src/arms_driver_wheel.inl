namespace cockpit_wheel {
// Resolve the two bar contacts together, before projecting the grip targets.
static void BarContacts(uintptr_t vehicle,const void* skeleton,const void* graphics,
    M4 (&wrists)[2],fc2vr::tracking::Vec3 (&offsets)[2]);
}
struct WheelGripFingers {
    int ids[15]{};
    M4 relative[15]{};
    int count=0;
    void Apply(M4* shown,int n,int wrist,bool* nativeWheel) const {
        if(count!=n || wrist<0 || wrist>=n) return;
        for(int i=0;i<15;++i) {
            shown[ids[i]]=Mul(relative[i],shown[wrist]);
            if(nativeWheel) nativeWheel[ids[i]]=false;
        }
    }
};
struct DriverWheelPose {
    const Bone* bones=nullptr;
    WheelGripFingers supportGrip{};
    int supportSide=0;
    uintptr_t vehicle=0;
    const void* skeleton=nullptr;
    const void* graphics=nullptr;
    M4 wrists[2]{},camera{};
    fc2vr::tracking::Vec3 palmOffsets[2]{};
};
static bool SteeringRim(uintptr_t vehicle,const void* skeleton,const void* graphics,const Bone* bones,int count,const M4& world,const M4& camera,
    const Frame& frame,fc2vr::wheel::Rim& rim,float& handCorrection,M4 (&wheelWrists)[2],WheelGripFingers& armedGrip) {
    using namespace fc2vr::tracking;
    static SRWLOCK poseLock=SRWLOCK_INIT;
    static DriverWheelPose last;
    if(!vehicle || !(frame.worldScale>.01f) || !std::isfinite(frame.worldScale)) return false;
    const bool armed=DriverSidearmAnimating(vehicle);
    const int supportSide=frame.leftHanded?1:0;
    DriverWheelPose pose;
    if(armed) {
        AcquireSRWLockShared(&poseLock);
        if(last.vehicle==vehicle && last.skeleton==skeleton && last.graphics==graphics) pose=last;
        ReleaseSRWLockShared(&poseLock);
        if(!pose.vehicle) return false;
        if(pose.supportSide==supportSide) armedGrip=pose.supportGrip;
        if(armedGrip.count && pose.bones!=bones &&
            !fc2vr::presentation::MatchPlayerFingers(bones,count,g_slot[supportSide?12:20],supportSide,armedGrip.ids)) armedGrip.count=0;
    }
    const int wrist[]={g_slot[20],g_slot[12]};
    if(!armed) {
        pose.vehicle=vehicle;pose.skeleton=skeleton;pose.graphics=graphics;pose.camera=camera;
        for(int side=0;side<2;++side) {
            const int id=wrist[side];
            if(id<0 || id>=count) return false;
            pose.wrists[side]=MountBone(bones[id]);
            HandPalmOffset(bones,count,id,pose.palmOffsets[side]);
        }
    }
    // The gun animation keys both wrists and the camera. The last driving pose
    // defines the rim in seat space, so the current vehicle still carries it.
    const bool handlebars=controls::DriverHasHandlebars(vehicle);
    Vec3 palms[2]{},offsets[2]{pose.palmOffsets[0],pose.palmOffsets[1]};
    for(int side=0;side<2;++side) wheelWrists[side]=pose.wrists[side];
    if(handlebars) cockpit_wheel::BarContacts(vehicle,skeleton,graphics,wheelWrists,offsets);
    for(int side=0;side<2;++side) {
        wheelWrists[side]=Mul(wheelWrists[side],world);
        XformPt(wheelWrists[side],&offsets[side].x,&palms[side].x);
    }
    const auto axes=Mul(pose.camera,world);
    const auto direction=[&](int axis) {
        return Add(Add(Scale(Read3(axes.m[0]),g_perm[axis][0]),Scale(Read3(axes.m[1]),g_perm[axis][1])),
            Scale(Read3(axes.m[2]),g_perm[axis][2]));
    };
    if(handlebars) {
        if(!fc2vr::wheel::DriverHandlebars(palms[0],palms[1],direction(0),direction(1),frame.leftHanded,rim)) return false;
    } else if(!fc2vr::wheel::DriverRim(palms[0],palms[1],fc2vr::wheel::RimUnit(direction(0)),
        fc2vr::wheel::RimUnit(direction(2)),fc2vr::wheel::RimUnit(direction(1)),rim)) return false;
    if(!armed && vehicle==controls::DriverSidearmSeat()) {
        pose.bones=bones;
        pose.supportSide=supportSide;
        // The driving animation supplies the closed hand even when the VR wrist is free.
        // Cache the mapped joints once per rig, and their current shape in wrist space.
        static thread_local const Bone* mappedBones=nullptr;
        static thread_local int mappedCount=0,mappedWrist=-1,ids[15]{};
        static thread_local bool known=false;
        if(mappedBones!=bones || mappedCount!=count || mappedWrist!=wrist[supportSide]) {
            mappedBones=bones;mappedCount=count;mappedWrist=wrist[supportSide];
            known=fc2vr::presentation::MatchPlayerFingers(bones,count,wrist[supportSide],supportSide,ids);
        }
        M4 inverse;
        if(known && Inv(pose.wrists[supportSide],inverse)) {
            pose.supportGrip.count=count;
            for(int i=0;i<15;++i) {
                pose.supportGrip.ids[i]=ids[i];
                pose.supportGrip.relative[i]=Mul(MountBone(bones[ids[i]]),inverse);
            }
        }
        AcquireSRWLockExclusive(&poseLock);
        if(!DriverSidearmAnimating(vehicle)) last=pose;
        ReleaseSRWLockExclusive(&poseLock);
    }
    handCorrection=handlebars?0.f:cockpit_wheel::HandCorrection(vehicle,rim.nativePhase[1]);
    auto input=rim;
    for(float& phase:input.nativePhase) phase+=handCorrection;
    input.center=frame.inputReference.LocalPosition(Scale(frame.game.ReferencePosition(rim.center),1.f/frame.worldScale));
    input.right=frame.inputReference.LocalDirection(frame.game.ReferenceDirection(rim.right));
    input.up=frame.inputReference.LocalDirection(frame.game.ReferenceDirection(rim.up));
    input.normal=frame.inputReference.LocalDirection(frame.game.ReferenceDirection(rim.normal));
    input.radius/=frame.worldScale;
    controls::PublishWheelRim(vehicle,frame.source,input);
    {
        static thread_local uintptr_t reported=0;
        if(reported!=vehicle) {
            reported=vehicle;
            if(input.handlebars) {
                const auto left=fc2vr::wheel::HandlePosition(input,0),right=fc2vr::wheel::HandlePosition(input,1);
                LOG("ATV grips: local left %.3f %.3f %.3f, right %.3f %.3f %.3f",
                    left.x,left.y,left.z,right.x,right.y,right.z);
            } else LOG("wheel rim: local center %.3f %.3f %.3f, radius %.3f, phase %.2f %.2f",
                       input.center.x,input.center.y,input.center.z,input.radius,input.nativePhase[0],input.nativePhase[1]);
        }
    }
    return true;
}
