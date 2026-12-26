static void PoseWristwatch(const Bone* bones,int count,const uint8_t* skeleton,M4* world,
    const Frame& frame,unsigned freeHands) {
    if(!wristwatch::Enabled())return;
    using namespace fc2vr::tracking;
    using namespace fc2vr::presentation;
    using finger_detail::Unit;
    const int left=int(frame.leftHanded), right=left^1;
    const bool leftTracked=left ? frame.handAuthority && !frame.handSynth : frame.leftAuthority && !frame.leftSynth;
    if(!leftTracked || !frame.headAuthority || !frame.bodyOwner.skeleton || frame.fittingHands ||
       frame.map || frame.phone || controls::LoadingControls() || controls::MenuControls() ||
       controls::CinematicControls() || controls::WatchActive() || controls::ItemControls() ||
       !std::isfinite(frame.worldScale) || frame.worldScale<=0.f) return;

    // The SDK watch's mount is on the inside of this anatomical forearm.
    constexpr uint32_t ForearmTwist[]{0x42867873u,0xc5b955efu}; // D Forearm twist U
    int fore=-1;
    for(int i=0;i<count && i<512;++i) if(bones[i].hash==ForearmTwist[left]) {fore=i;break;}
    if(fore<0)return;
    const auto& arm=world[fore];
    auto x=Unit(Read3(arm.m[0]));
    const auto y=Unit(Read3(arm.m[1]));
    const auto z=Unit(Read3(arm.m[2]));
    auto normal=Add(Scale(y,-.996782f),Scale(z,.080160f));
    auto up=Add(Scale(y,.080160f),Scale(z,.996782f));
    if(frame.leftHanded) {
        const auto lateral=Unit(frame.game.Direction(Read3(frame.aimR)));
        auto mirror=[&](Vec3 v){return Subtract(v,Scale(lateral,2.f*DotProduct(v,lateral)));};
        x=Scale(mirror(x),-1.f);
        normal=mirror(normal);
        up=mirror(up);
    }
    // SDK kMount, projected onto the face axes, plus the dial pivot depth.
    const Vec3 center=wristwatch::FaceCenter(Read3(arm.m[3]),x,up,normal,wristwatch::OnTop());
    auto localDirection=[&](Vec3 v) {
        return frame.inputReference.LocalDirection(frame.game.ReferenceDirection(v));
    };
    const bool free=freeHands&(1u<<right);
    const auto localCenter=wristwatch::LocalCenter(frame.game,frame.inputReference,frame.worldScale,center);
    if(!detail::Finite(localCenter) || DotProduct(normal,normal)<.9f)return;
    wristwatch::Mount mount{localCenter,localDirection(x),localDirection(up),localDirection(normal),
        frame.source,reinterpret_cast<uintptr_t>(skeleton),free};
    const int wrist=g_slot[frame.leftHanded?20:12];
    int digits[15]{};
    if(free && MatchPlayerFingers(bones,count,wrist,right,digits)) {
        // Test the visible gap between distal joints, before steering them
        // to the bezel. Track the same contact even with controller offsets.
        const auto pinch=Scale(Add(Read3(world[digits[2]].m[3]),Read3(world[digits[14]].m[3])),.5f);
        mount.pinch=wristwatch::LocalCenter(frame.game,frame.inputReference,frame.worldScale,pinch);
        mount.hasPinch=detail::Finite(mount.pinch);
    }
    wristwatch::Publish(mount);
    static ULONGLONG nextMount=0;
    if(controls::BoatDriver() && GetTickCount64()>=nextMount){
        auto ms=GetTickCount64();nextMount=ms+250;
        DLOG("mount t=%llu top=%d center=%.3f,%.3f,%.3f normal=%.3f,%.3f,%.3f up=%.3f,%.3f,%.3f",ms,int(wristwatch::OnTop()),center.x,center.y,center.z,normal.x,normal.y,normal.z,up.x,up.y,up.z);
    }
    if(!mount.hasPinch || !wristwatch::OwnsGrip())return;
    wristwatch::Display display;
    if(!wristwatch::Read(frame.source,reinterpret_cast<uintptr_t>(skeleton),display) || !display.gripping)return;

    auto matrix=[&](int index) {
        Matrix result;
        std::memcpy(result.data(),world[index].m,64);
        result[3]=result[7]=result[11]=0;result[15]=1;
        return result;
    };
    const auto hand=matrix(wrist);
    Matrix inverse;
    if(!Inverse(hand,inverse))return;
    FingerPose fingers;
    for(unsigned i=0;i<fingers.size();++i) fingers[i]=Multiply(matrix(digits[i]),inverse);
    if(!finger_detail::Fits(fingers))return;
    const auto index=finger_detail::Position(fingers[0]), thumb=finger_detail::Position(fingers[12]);
    const finger_detail::HandAxes axes(fingers);
    const auto palm=axes.palm;
    const auto localNormal=Subtract(PosePoint(inverse,Add(center,normal)),PosePoint(inverse,center));
    const auto spread=Subtract(index,thumb);
    const auto axis=Unit(Subtract(spread,Scale(localNormal,DotProduct(spread,localNormal))));
    if(DotProduct(axis,axis)<.9f)return;
    const auto at=PosePoint(inverse,Add(center,Scale(normal,.008f)));
    const auto edge=Scale(axis,wristwatch::CaseRadius+.004f);
    if(!finger_detail::AimTip(fingers,0,Add(at,edge),Scale(palm,-1)) ||
       !finger_detail::AimTip(fingers,12,Subtract(at,edge),axis))return;
    // Relax the other three fingers progressively away from the pinch.
    for(unsigned d=1;d<4;++d) {
        const auto forward=Unit(Add(axes.forward,Scale(axes.thumbSide,-.065f*d)));
        if(!finger_detail::AimDigit(fingers,d*3,Add(forward,Scale(palm,.48f+.14f*d)),
            Add(Scale(forward,.36f-.14f*d),palm)))return;
    }
    for(unsigned digit=0;digit<15;digit+=3) for(unsigned joint=0;joint<3;++joint) {
        const auto final=Multiply(fingers[digit+joint],hand);
        std::memcpy(world[digits[digit+joint]].m,final.data(),64);
    }
}
