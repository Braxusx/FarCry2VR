// A driven vehicle publishes rigid cabin parts from the corresponding model bones.
// Only lend the native publisher a wheel orientation while copying visible parts.
// Bone translation, non-affine channels, animation state and physics stay native.
namespace cockpit_wheel {
using Publish=void (__fastcall*)(uint8_t*,void*);
static Publish original=nullptr;
struct Profile { uint32_t root; int wheel; float axis[3]; bool handlebars=false; };
static constexpr Profile profiles[]{
    {0xcbf1970a,7,{0,1,0}},   // Datsun
    {0xc76cf367,39,{0,1,0}},  // Wrangler
    {0xa4afc11f,6,{0,0,-1}},  // Liberty
    {0x114917f3,14,{0,-1,0}}, // Rover
    {0xcf6a073e,6,{0,0,-1}},  // Big truck
    {0x8887d5e0,16,{0,-1,0}}, // Utility truck
    {0x743adca0,6,{0,0,-1},true} // Fortune's Pack quad
};
struct Binding {
    uint8_t* gfx=nullptr;
    Handle* handle=nullptr;
    uint64_t id=0;
    uintptr_t vehicle=0;
    Bone* bones=nullptr;
    uint8_t* skeleton=nullptr;
    int count=0;
    const Profile* profile=nullptr;
    int partIndex=-1;
    uint64_t hold=0;
    M4 wheelRelative{};
    float grabDegrees=0,shownDegrees=0;
    bool shown=false;
};
static Profile tillerProfile{};
static uint32_t tillerHash=0;
static Binding active;
static SRWLOCK lock=SRWLOCK_INIT;
static std::atomic<uint8_t*> graphics{nullptr};
static std::atomic<unsigned> reported{0};
static SRWLOCK handLock=SRWLOCK_INIT;
struct HandPhase { uintptr_t vehicle=0; uint64_t hold=0; float shown=0,initial=0,native=0; bool calibrated=false; };
static HandPhase hand;
static controls::DirectWheelPose barShown{};
static bool TillerAngle(const controls::DirectWheelPose& request,float& degrees){
    AcquireSRWLockShared(&handLock);
    const auto pose=barShown;
    ReleaseSRWLockShared(&handLock);
    degrees=pose.degrees;
    return pose.tiller && pose.vehicle==request.vehicle && pose.hold==request.hold;
}
struct BarGrip {
    bool active=false;
    const void* skeleton=nullptr;
    const void* graphics=nullptr;
    M4 stem{},relative[2]{};
    fc2vr::tracking::Vec3 offsets[2]{};
};
static BarGrip bar; // protected by handLock, in local rider coordinates

static void UpdateHands(const Binding& b) {
    AcquireSRWLockExclusive(&handLock);
    barShown={};
    if(b.shown && b.profile==&tillerProfile && tillerProfile.root==0x3222b9e6u &&
       tillerProfile.wheel==8 && tillerHash==0x677c1b18u)
        barShown={b.vehicle,b.hold,b.shownDegrees*tillerProfile.axis[0],true};
    if(!b.shown || b.profile==&tillerProfile) hand={};
    else {
        if(hand.vehicle!=b.vehicle || hand.hold!=b.hold) {
            hand={b.vehicle,b.hold};
            bar.active=b.profile->handlebars;
            if(bar.active) {
                bar.skeleton=bar.graphics=nullptr;
                // Verified ATV rig 743adca0. The vehicle root in the native
                // rider's frame is 348 mm forward and 838 mm below the seat.
                // Use the rigid steering bone, never a moving world-space
                // entity sampled on a different tick from the rider.
                bar.stem=Mul(b.wheelRelative,Translate(0,.3482f,-.8381f));
            }
        }
        hand.shown=b.profile->handlebars ? fc2vr::wheel::HandlebarDegrees(b.shownDegrees-b.grabDegrees) : b.shownDegrees;
    }
    ReleaseSRWLockExclusive(&handLock);
}

static void BarContacts(uintptr_t vehicle,const void* skeleton,const void* graphics,
    M4 (&wrists)[2],fc2vr::tracking::Vec3 (&offsets)[2]) {
    AcquireSRWLockExclusive(&handLock);
    if(hand.vehicle==vehicle && hand.hold && bar.active && skeleton && graphics) {
        // Latch both grips at acquisition. The stock rider keeps animating
        // toward a smaller turn, even while the physical bars are stationary.
        if(bar.skeleton!=skeleton || bar.graphics!=graphics) {
            M4 inverse;
            if(!Inv(bar.stem,inverse)) { ReleaseSRWLockExclusive(&handLock);return; }
            for(int side=0;side<2;++side) {
                bar.relative[side]=Mul(wrists[side],inverse);
                bar.offsets[side]=offsets[side];
            }
            bar.skeleton=skeleton;bar.graphics=graphics;
        }
        const float axis[3]={0,0,-1};
        const auto turned=Mul(RotMat(axis,hand.shown*.01745329252f),bar.stem);
        for(int side=0;side<2;++side) {
            wrists[side]=Mul(bar.relative[side],turned);
            offsets[side]=bar.offsets[side];
        }
    }
    ReleaseSRWLockExclusive(&handLock);
}

static bool HasPart(uint8_t* gfx,int wheel,int& index,const float* expected=nullptr) {
    const auto parts=*reinterpret_cast<uint8_t***>(gfx+0x30);
    const auto count=*reinterpret_cast<unsigned*>(gfx+0x34);
    if(!parts || !count || count>128 || IsBadReadPtr(parts,count*sizeof(*parts))) return false;
    if(index>=0 && static_cast<unsigned>(index)<count) {
        const auto* part=parts[index];
        if(part && !IsBadReadPtr(part,0x80) && part[0x30] && *reinterpret_cast<const int*>(part+8)==wheel)
            return !expected || !memcmp(part+0x40,expected,64);
    }
    index=-1;
    for(unsigned i=0;i<count;++i) {
        const auto* part=parts[i];
        if(!part || IsBadReadPtr(part,0x80) || !part[0x30] || *reinterpret_cast<const int*>(part+8)!=wheel) continue;
        if(expected && memcmp(part+0x40,expected,64)) return false;
        index=static_cast<int>(i);
    }
    return index>=0;
}
static bool Bind(Handle* handle,const controls::DirectWheelPose& grip,Binding& next) {
    auto* entity=handle->ent;
    auto* gfx=static_cast<uint8_t*>(GetComp(entity,0x10fdf1ac));
    if(!gfx || IsBadReadPtr(gfx,0x111) || *reinterpret_cast<Handle**>(gfx+8)!=handle) return false;
    const auto getSkel=reinterpret_cast<GetSkel_t>((*reinterpret_cast<void***>(gfx))[0x78/4]);
    auto* skel=static_cast<uint8_t*>(getSkel(gfx,nullptr));
    if(!skel || IsBadReadPtr(skel+0x20,16)) return false;
    auto* bones=*reinterpret_cast<Bone**>(skel+0x20);
    const int count=*reinterpret_cast<int*>(skel+0x2c);
    if(!bones || bones!=*reinterpret_cast<Bone**>(gfx+0x100) || count<=0 || count>128 ||
        IsBadReadPtr(bones,count*sizeof(Bone)) || bones[0].parent!=-1) return false;
    if(grip.tiller) {
        // Observe the local boat in root space. Require a single rigid visible
        // leaf on a stationary transverse pivot responding to two steering samples.
        struct Probe {
            uint64_t hold=0;
            Bone* rig=nullptr;
            M4 neutral[128]{};
            bool valid[128]{};
            int last=-1;
            float previous=0;
            unsigned samples=0;
        };
        static Probe probe;
        M4 inv;
        if(!Inv(MountBone(bones[0]),inv))return false;
        const bool first=probe.hold!=grip.hold || probe.rig!=bones;
        if(first){
            if(fabsf(grip.degrees)>2)return false;
            probe={};probe.hold=grip.hold;probe.rig=bones;
            DLOG("boat probe root=%08x bones=%d",bones[0].hash,count);
        }
        int candidate=-1,hits=0,part=-1;
        float angle=0;
        for(int i=1;i<count;++i){
            int index=-1;
            if(!HasPart(gfx,i,index))continue;
            auto rel=Mul(MountBone(bones[i]),inv);
            if(!fc2vr::diagnostic::WheelRigid(&rel.m[0][0]))continue;
            if(first){
                bool leaf=true;
                for(int j=1;j<count;++j)if(bones[j].parent==i)leaf=false;
                probe.neutral[i]=rel;probe.valid[i]=leaf;
                DLOG("boat rig=%08x i=%d hash=%08x parent=%d leaf=%d pivot=%.3f,%.3f,%.3f",
                    bones[0].hash,i,bones[i].hash,bones[i].parent,int(leaf),rel.m[3][0],rel.m[3][1],rel.m[3][2]);
                continue;
            }
            M4 inverse;
            if(!Inv(probe.neutral[i],inverse))continue;
            auto rotation=Mul(inverse,rel);
            const float x=atan2f(rotation.m[1][2],rotation.m[2][2]);
            const float displacement=Dist(rel.m[3],probe.neutral[i].m[3]);
            if(probe.samples<20 && (fabsf(x)>.01f || rotation.m[0][0]<.9999f || displacement>.002f))
                DLOG("boat sample i=%d command=%.2f x=%.3f y=%.3f z=%.3f shift=%.4f",i,grip.degrees,x,rotation.m[2][0],rotation.m[0][1],displacement);
            if(!probe.valid[i] || displacement>.004f || fabsf(grip.degrees)<3 || fabsf(x)<.035f || fabsf(x)>.85f ||
                hypotf(rotation.m[0][1],rotation.m[0][2])>.01f || rotation.m[0][0]<.999f)continue;
            ++hits;candidate=i;part=index;angle=x;
        }
        ++probe.samples;
        if(hits!=1){probe.last=-1;return false;}
        const bool confirmed=probe.last==candidate && probe.previous*angle*grip.degrees>0;
        probe.last=candidate;probe.previous=angle*grip.degrees;
        if(!confirmed)return false;
        tillerProfile={bones[0].hash,candidate,{angle*grip.degrees>0?1.f:-1.f,0,0}};
        tillerHash=bones[candidate].hash;
        next.gfx=gfx;next.handle=handle;next.id=RepairId(handle);next.vehicle=grip.vehicle;next.bones=bones;
        next.skeleton=skel;next.count=count;next.profile=&tillerProfile;next.hold=grip.hold;
        next.partIndex=part;next.wheelRelative=probe.neutral[candidate];
        DLOG("tiller hinge=%d hash=%08x sign=%.0f",candidate,tillerHash,tillerProfile.axis[0]);
        return true;
    }
    for(const auto& p:profiles) {
        if(bones[0].hash!=p.root || p.handlebars!=controls::DriverHasHandlebars(grip.vehicle) ||
            p.wheel>=count || bones[p.wheel].hash!=0x338f7d0cu ||
            bones[p.wheel].parent!=0 || !HasPart(gfx,p.wheel,next.partIndex)) continue;
        for(int i=1;i<count;++i) if(bones[i].parent==p.wheel) return false;
        M4 inverse;
        if(!Inv(MountBone(bones[0]),inverse)) return false;
        next.gfx=gfx;next.handle=handle;next.id=RepairId(handle);next.vehicle=grip.vehicle;next.bones=bones;
        next.skeleton=skel;next.count=count;next.profile=&p;next.hold=grip.hold;next.grabDegrees=grip.degrees;
        next.wheelRelative=Mul(MountBone(bones[p.wheel]),inverse);
        return fc2vr::diagnostic::WheelRigid(&next.wheelRelative.m[0][0]);
    }
    return false;
}

static bool SameGraphics(const Binding& b,uint8_t* gfx) {
    if(!gfx || gfx!=b.gfx || !b.profile || !b.bones || !b.handle || !b.skeleton ||
        IsBadReadPtr(gfx,0x111) || *reinterpret_cast<Handle**>(gfx+8)!=b.handle ||
        RepairId(b.handle)!=b.id || *reinterpret_cast<Bone**>(gfx+0x100)!=b.bones) return false;
    const auto getSkel=reinterpret_cast<GetSkel_t>((*reinterpret_cast<void***>(gfx))[0x78/4]);
    const auto skel=static_cast<uint8_t*>(getSkel(gfx,nullptr));
    return skel==b.skeleton && !IsBadReadPtr(skel+0x20,16) && *reinterpret_cast<Bone**>(skel+0x20)==b.bones &&
        *reinterpret_cast<int*>(skel+0x2c)==b.count && !IsBadReadPtr(b.bones,b.count*sizeof(Bone)) &&
        b.bones[0].hash==b.profile->root && b.bones[b.profile->wheel].hash==(b.profile==&tillerProfile?tillerHash:0x338f7d0cu);
}

// Called at the original graphics publisher and also from the local camera tick
// when a stationary vehicle has no simulation-driven graphic update.
static void Present(uint8_t* gfx,void* edx,Publish native) {
    if(gfx!=graphics.load(std::memory_order_acquire) || !gfx) {native(gfx,edx);return;}
    controls::DirectWheelPose grip;
    const bool current=controls::ReadDirectWheel(grip);
    AcquireSRWLockExclusive(&lock);
    auto& b=active;
    if(!SameGraphics(b,gfx)) {
        if(gfx==b.gfx) {b.shown=false;UpdateHands(b);}
        ReleaseSRWLockExclusive(&lock);native(gfx,edx);return;
    }
    if(!current || grip.vehicle!=b.vehicle || grip.hold!=b.hold) {
        if(b.shown) DirtyRepairHood(gfx);
        b.shown=false;UpdateHands(b);
        ReleaseSRWLockExclusive(&lock);native(gfx,edx);return;
    }
    auto& wheel=b.bones[b.profile->wheel];
    const float turn=grip.degrees-b.grabDegrees;
    const float delta=(b.profile->handlebars?fc2vr::wheel::HandlebarDegrees(turn):turn)*.01745329252f;
    const bool boat=b.profile==&tillerProfile;
    const auto rot=RotMat(b.profile->axis,delta);
    auto relative=boat?Mul(b.wheelRelative,rot):Mul(rot,b.wheelRelative);
    if(boat)memcpy(relative.m[3],b.wheelRelative.m[3],12);
    const auto pose=Mul(relative,MountBone(b.bones[0]));
    if(!fc2vr::diagnostic::WheelRigid(&pose.m[0][0]) || !DirtyRepairHood(gfx)) {
        b.shown=false;UpdateHands(b);
        ReleaseSRWLockExclusive(&lock);native(gfx,edx);return;
    }
    float originalRows[3][3];
    for(int r=0;r<3;++r) {
        memcpy(originalRows[r],wheel.model+4*r,12);
        memcpy(wheel.model+4*r,pose.m[r],12);
    }
    native(gfx,edx);
    b.shown=HasPart(gfx,b.profile->wheel,b.partIndex,wheel.model);
    if(b.shown) {
        b.shownDegrees=grip.degrees;
        const auto bit=boat?0x80000000u:1u<<unsigned(b.profile-profiles);
        if(!(reported.fetch_or(bit)&bit)) LOG("motion wheel: direct cockpit part verified for rig %08x",b.profile->root);
    }
    UpdateHands(b);
    for(int r=0;r<3;++r) memcpy(wheel.model+4*r,originalRows[r],12);
    // Mark the restored authored model dirty for the next native publication,
    // including graphics detachment, model swaps or a seat change before our next tick.
    DirtyRepairHood(gfx);
    if(!b.shown) native(gfx,edx);
    ReleaseSRWLockExclusive(&lock);
}

static void Tick(void* pawn) {
    if(!original) return;
    controls::DirectWheelPose grip;
    const bool requested=pawn && controls::ReadDirectWheel(grip);
    if(!requested && !graphics.load()) return;
    auto handle=pawn?static_cast<Handle*>(controls::MountedVehicleHandle(pawn)):nullptr;
    const bool matches=requested && !IsBadReadPtr(reinterpret_cast<void*>(grip.vehicle+8),4) &&
        *reinterpret_cast<Handle**>(grip.vehicle+8)==handle && handle && !IsBadReadPtr(handle,sizeof *handle) && handle->ent;
    AcquireSRWLockExclusive(&lock);
    const bool same=matches && active.handle==handle && active.id==RepairId(handle) &&
        active.vehicle==grip.vehicle && active.hold==grip.hold &&
        SameGraphics(active,static_cast<uint8_t*>(GetComp(handle->ent,0x10fdf1ac)));
    uint8_t* restore=nullptr;
    Handle* retiring=nullptr;
    if(!same) {
        retiring=active.handle;
        if(active.shown && retiring && retiring->ent && RepairId(retiring)==active.id &&
            !IsBadReadPtr(retiring->ent+0x2c,4) && *reinterpret_cast<Handle**>(retiring->ent+0x2c)==retiring) {
            // Reacquire via the live entity before touching an old graphics component.
            auto* live=static_cast<uint8_t*>(GetComp(retiring->ent,0x10fdf1ac));
            if(live==active.gfx && DirtyRepairHood(live)) restore=live;
        }
        active={};UpdateHands(active);graphics.store(nullptr,std::memory_order_release);
    }
    ReleaseSRWLockExclusive(&lock);
    if(restore) original(restore,nullptr);
    if(retiring) HandleRelease(retiring);
    if(!matches) return;
    if(!same) {
        static uintptr_t lastVehicle=0;
        static uint64_t lastId=0,lastHold=0,nextAttempt=0;
        const auto now=GetTickCount64(),id=RepairId(handle);
        if(grip.vehicle==lastVehicle && id==lastId && grip.hold==lastHold && now<nextAttempt) return;
        Binding next;
        if(!Bind(handle,grip,next)) {
            lastVehicle=grip.vehicle;lastId=id;lastHold=grip.hold;nextAttempt=now+(grip.tiller?45:250);return;
        }
        nextAttempt=0;
        ++handle->ref; // Game-thread ownership, released after the stock pose is restored.
        AcquireSRWLockExclusive(&lock);active=next;graphics.store(next.gfx,std::memory_order_release);ReleaseSRWLockExclusive(&lock);
    }
    AcquireSRWLockShared(&lock);
    auto* gfx=(!active.shown || active.shownDegrees!=grip.degrees)?active.gfx:nullptr;
    ReleaseSRWLockShared(&lock);
    if(gfx) Present(gfx,nullptr,original);
}

static float HandCorrection(uintptr_t vehicle,float nativeRightPhase) {
    if(!graphics.load()) return 0;
    AcquireSRWLockExclusive(&handLock);
    float correction=0;
    if(hand.vehicle==vehicle && hand.hold) {
        if(!hand.calibrated) {
            hand.native=nativeRightPhase;hand.initial=hand.shown;hand.calibrated=true;
        }
        const float target=hand.native-(hand.shown-hand.initial)*.01745329252f;
        correction=std::remainder(target-nativeRightPhase,6.283185307f);
    }
    ReleaseSRWLockExclusive(&handLock);
    return correction;
}
} // namespace cockpit_wheel
