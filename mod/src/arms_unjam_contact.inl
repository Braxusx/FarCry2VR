// Supported held-weapon contact. The game thread publishes copied geometry; arm and
// render workers never follow weapon/native pointers or modify tracked input.
namespace unjam_contact {
using fc2vr::tracking::Vec3;
using fc2vr::presentation::Matrix;
using fc2vr::unjam::Shape;
struct Snapshot {
    fc2vr::unjam_pose::Geometry geometry{};
    fc2vr::authority::Stamp source{};
    fc2vr::tracking::BodyOwner bodyOwner{};
    uintptr_t weapon=0;
    uint64_t roomEpoch=0,revision=0;
    float worldScale=1;
    bool runtimePalm[2]{},twoHand=false;
    Vec3 previousPalm{},currentPalm{},proxyPalm{};
    bool sweepValid=false;
};
struct Applied { Snapshot snapshot{};Vec3 palmInLeft{},correction{};bool valid=false;Vec3 push{}; };
static SRWLOCK lock=SRWLOCK_INIT;
static Snapshot published;
static uint64_t revision=0;
static Matrix Controller(const Frame& f,int side) {
    return fc2vr::presentation::Controller(f.game,Read3(side?f.aimR:f.laimR),Read3(side?f.aimU:f.laimU),
        Read3(side?f.aimB:f.laimB),Read3(side?f.gripO:f.lgripO),{});
}
static bool Eligible(const Frame& f) {
    return f.valid && f.weapon && f.handValid && f.leftValid && f.headValid
        && f.handAuthority && f.leftAuthority && f.headAuthority && f.pumpTracked[0] && f.pumpTracked[1]
        && !f.handSynth && !f.leftSynth && !f.map && !f.phone && !f.bonePubSeat
        && f.runtimePalm[0] && f.runtimePalm[1] && f.bodyOwner.skeleton && f.bodyOwner.graphics
        && std::isfinite(f.worldScale) && f.worldScale>0
        && controls::HandPresentationControls() && !controls::VehicleMode() && !controls::LoadingControls();
}
static bool Context(const Snapshot& s,const Frame& f) {
    return s.weapon==reinterpret_cast<uintptr_t>(f.weapon) && s.bodyOwner.Matches(f.bodyOwner.skeleton,f.bodyOwner.graphics)
        && s.roomEpoch==f.roomEpoch && s.twoHand==f.twoHand && s.source.generation==f.source.generation
        && s.source.handGeneration[0]==f.source.handGeneration[0] && s.source.handGeneration[1]==f.source.handGeneration[1]
        && s.runtimePalm[0]==f.runtimePalm[0] && s.runtimePalm[1]==f.runtimePalm[1] && s.worldScale==f.worldScale;
}
static void Clear() {
    AcquireSRWLockExclusive(&lock);published={};++revision;ReleaseSRWLockExclusive(&lock);
}
static Shape ShapeFor(uint32_t key) {
    Shape s;
    auto box=[&](Vec3 low,Vec3 high) {
        s.boxes[s.count++]={fc2vr::tracking::Scale(fc2vr::tracking::Add(low,high),.5f),
            fc2vr::tracking::Scale(fc2vr::tracking::Subtract(high,low),.5f)};
    };
    // Private indexed XBG extents, in rest-root metres (+Y muzzle, +Z top).
    // The caller publishes current root*gfx, not the bare gfx transform.
    switch(key) {
    case 0x4e25cb7b: // Makarov: slide and grip; no trigger-guard air volume.
        box({-.018f,-.122f,.089f},{.018f,.095f,.130f});
        box({-.017f,-.125f,-.046f},{.020f,-.040f,.080f});break;
    case 0x08c66af9: // 6P9: omit the silencer from maintenance contact.
        box({-.018f,-.122f,.085f},{.020f,.072f,.130f});
        box({-.017f,-.125f,-.046f},{.020f,-.040f,.080f});break;
    case 0x1caea95c:
        box({-.017f,-.091f,.084f},{.020f,.133f,.137f});
        box({-.020f,-.122f,-.040f},{.022f,-.030f,.090f});break;
    case 0x2fa6d47e:
        box({-.023f,-.046f,.064f},{.030f,.207f,.118f});
        box({-.020f,-.068f,-.066f},{.023f,.040f,.064f});break;
    case 0x29630135: // LOD0 indexed triangles clipped into seven root-Y slabs.
        box({-.025f,-.321f,-.119f},{.022f,-.200f,.021f});
        box({-.019f,-.200f,-.085f},{.016f,-.070f,.035f});
        box({-.017f,-.070f,-.056f},{.014f,.070f,.081f});
        box({-.027f,.070f,-.011f},{.016f,.285f,.105f});
        box({-.024f,.285f,.019f},{.021f,.500f,.094f});
        box({-.018f,.500f,.033f},{.014f,.640f,.094f});
        box({-.018f,.640f,.033f},{.014f,.825f,.097f});break;
    }
    return s;
}
static bool Publish(const Frame& f,const Matrix& contactWorld,const Shape& shape) {
    const auto now=GetTickCount64();Matrix inverseRight;
    if(!Eligible(f) || !fc2vr::authority::Fresh(f.source,f.source,now,0)
        || !fc2vr::authority::Fresh(f.source,f.source,now,1) || !fc2vr::unjam::detail::Valid(shape)
        || !fc2vr::presentation::detail::Rigid(contactWorld)
        || !fc2vr::presentation::Inverse(Controller(f,1),inverseRight)) {Clear();return false;}
    Snapshot next;
    next.source=f.source;next.weapon=reinterpret_cast<uintptr_t>(f.weapon);next.bodyOwner=f.bodyOwner;
    next.roomEpoch=f.roomEpoch;next.worldScale=f.worldScale;next.twoHand=f.twoHand;
    next.runtimePalm[0]=f.runtimePalm[0];next.runtimePalm[1]=f.runtimePalm[1];
    next.geometry={fc2vr::presentation::Multiply(contactWorld,inverseRight),shape,f.worldScale};
    if(!fc2vr::presentation::detail::Rigid(next.geometry.weaponFromRight)) {Clear();return false;}
    AcquireSRWLockExclusive(&lock);
    if(published.revision && Context(published,f) && f.source.sequence<published.source.sequence) {
        ReleaseSRWLockExclusive(&lock);return false;
    }
    // Preserve calibration through one owned jam. Re-reading an animated gfx
    // each tick would turn its one-frame lag into apparent support-hand motion.
    const bool retain=published.revision && Context(published,f)
        && fc2vr::authority::Fresh(published.source,f.source,now,0)
        && fc2vr::authority::Fresh(published.source,f.source,now,1)
        && memcmp(&published.geometry.shape,&shape,sizeof shape)==0;
    if(retain) {next.geometry=published.geometry;next.revision=published.revision;}
    else next.revision=++revision;
    const Vec3 offset{-g_c.handOfs[0],g_c.handOfs[1],g_c.handOfs[2]};
    const bool havePalm=fc2vr::unjam_pose::Local(next.geometry,Controller(f,1),
        fc2vr::unjam_pose::Point(Controller(f,0),offset),next.currentPalm);
    if(!havePalm) {published={};++revision;ReleaseSRWLockExclusive(&lock);return false;}
    next.previousPalm=next.currentPalm;
    if(retain && f.source.sequence>=published.source.sequence) {
        next.previousPalm=f.source.sequence==published.source.sequence?published.previousPalm:published.proxyPalm;
        next.sweepValid=f.source.sequence>published.source.sequence || published.sweepValid;
    }
    next.proxyPalm=fc2vr::unjam_pose::Resolve(fc2vr::unjam_pose::MetricShape(next.geometry),next.previousPalm,next.currentPalm);
    published=next;ReleaseSRWLockExclusive(&lock);return true;
}
static bool Read(const Frame& f,Snapshot& out) {
    if(!Eligible(f)) return false;
    Snapshot s;AcquireSRWLockShared(&lock);s=published;ReleaseSRWLockShared(&lock);
    const auto now=GetTickCount64();
    if(!s.revision || !Context(s,f) || !fc2vr::authority::Fresh(s.source,f.source,now,0)
        || !fc2vr::authority::Fresh(s.source,f.source,now,1)) return false;
    out=s;return true;
}
static bool Current(const Snapshot& s,const Frame& f) {
    Snapshot current;
    return Read(f,current) && current.revision==s.revision && Context(s,f)
        && fc2vr::authority::Fresh(s.source,f.source,GetTickCount64(),0)
        && fc2vr::authority::Fresh(s.source,f.source,GetTickCount64(),1);
}
static Vec3 PalmOffset() {return {-g_c.handOfs[0],g_c.handOfs[1],g_c.handOfs[2]};}
// Raw calibrated grip is already the runtime palm. The same configured offset
// is used by the free-hand anatomical anchor in Apply; no posed bone is input.
static bool LocalPalm(const Frame& f,const Snapshot& s,Vec3& palm) {
    if(!Current(s,f)) return false;
    return fc2vr::unjam_pose::Local(s.geometry,Controller(f,1),
        fc2vr::unjam_pose::Point(Controller(f,0),PalmOffset()),palm);
}
static bool Prepare(const Frame& f,Applied& applied) {
    applied={};Snapshot s;if(f.twoHand||!Read(f,s))return false;
    const auto left=Controller(f,0),right=Controller(f,1);const auto offset=PalmOffset();
    const auto palm=fc2vr::unjam_pose::Point(left,offset);Vec3 local,full;
    if(!fc2vr::unjam_pose::Local(s.geometry,right,palm,local)
        ||!fc2vr::unjam_pose::Correction(s.geometry,right,s.sweepValid?s.previousPalm:local,palm,full))return false;
    applied={s,offset,{},true};applied.push=fc2vr::unjam_pose::GunPush(full,f.worldScale);
    // Apply commits this push to the gun immediately. The support-hand offset
    // stays zero until Clamp actually writes the wrist, including publication races.
    return true;
}
static bool Clamp(const Frame& f,M4& wrist,Vec3 localPalm,Applied& applied) {
    if(f.twoHand)return false;
    if(!applied.valid) {
        if(!Prepare(f,applied))return false;
        applied.push={}; // No earlier gun-pose preparation committed a push.
    }
    const auto s=applied.snapshot;if(!Current(s,f))return false;
    Matrix w;memcpy(w.data(),wrist.m,64);const auto left=Controller(f,0),right=Controller(f,1);
    const auto palm=fc2vr::unjam_pose::Point(w,localPalm);Vec3 local;Matrix inverseLeft;
    if(!fc2vr::unjam_pose::Local(s.geometry,right,palm,local)
        ||!fc2vr::presentation::Inverse(left,inverseLeft)) return false;
    Vec3 correction;
    if(!fc2vr::unjam_pose::Correction(s.geometry,right,s.sweepValid?s.previousPalm:local,palm,correction)) return false;
    correction=fc2vr::tracking::Add(correction,applied.push);
    applied.palmInLeft=fc2vr::unjam_pose::Point(inverseLeft,palm);applied.correction=correction;
    wrist.m[3][0]+=correction.x;wrist.m[3][1]+=correction.y;wrist.m[3][2]+=correction.z;
    return true;
}
} // namespace unjam_contact
