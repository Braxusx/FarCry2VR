// Verified GOG and Steam 1.03 profiles. See docs/ONFOOT_CAMERA.md for native ABI/provenance evidence.
// Included in arms.cpp after native ownership helpers. No skeleton, entity,
// physics, animation or published-world writes are made here.
static bool BoatFreeLeft(const Frame& f) {
    return g_c.ik && g_c.freeLeftHand && f.boatDriver && f.boatDriver==controls::BoatDriver()
        && f.leftValid && f.leftAuthority && !f.leftSynth
        && !f.weapon && !f.twoHand && !f.map && !f.phone && !controls::MapOpen() && !controls::PhoneOut()
        && !controls::LoadingControls() && !controls::MenuControls();
}
namespace late {
using namespace fc2vr::presentation;
constexpr unsigned History=16, Resources=32, MarkerResources=256, MaxBones=512, MaxSkin=512;
struct Source {
    Frame frame{}; // game.P is ROOT-RELATIVE, following the exact Apply transport
    Matrix root{}, handWorld[2]{},chestWorld{},torsoCorrection{};
    int chest=-1;
    bool chestLate=false, quietTorso=false;
    ArmPoints arms[2]{};
    SupportHold support{};
    unjam_contact::Applied contact{};
    uintptr_t skeleton=0,graphics=0;
    uint64_t body=0;
    int hand[2]={-1,-1};
    bool rightWristPinned=false;
};
struct Pose { Source source{}; Bone* workerBones=nullptr; unsigned count=0; Matrix models[MaxBones]{}; int8_t side[MaxBones]{}; };
struct Skin {
    Source source{}; const Matrix* output=nullptr; unsigned count=0;
    Matrix raw[MaxSkin]{}; int8_t side[MaxSkin]{};
    bool prone=false;
    fc2vr::prone::Joint clothing[MaxSkin]{};
};
struct World {
    Source source{};
    uint64_t handle=0;
    Matrix raw{},wristLocal{};
    Vec3 fraction{},gpsSeat{};
    int side=1;
    bool nested=false, wristBoundOnly=false;
    ReloadAmmoPresentation shell{};
    uint8_t* holsterGraphics=nullptr;
    Vec3 holsterShift{};
    uint8_t* roundGraphics=nullptr;
    uint8_t* weaponGraphics=nullptr;
    const uint8_t* mortarRound=nullptr;
};
struct PhysicalLens { Source source{};Matrix frame{},raw{};Vec3 fraction{};uint32_t key=0;uintptr_t graphics=0;bool valid=false;bool skinned=false; };
static PhysicalLens physicalLens;
static struct BoltSeat {Source source;Matrix world;uintptr_t graphics;} boltSeat;
static Pose poses[History]; static unsigned poseNext=0;
static Skin skins[Resources]; static unsigned skinNext=0;
static World worlds[Resources]; static unsigned worldNext=0;
static World markerWorlds[MarkerResources]; static unsigned markerWorldNext=0;
struct MarkerStats {
    unsigned requests=0,incompatible=0,unmatched=0,ambiguous=0,rounded=0,corrected=0;
};
static thread_local MarkerStats markerStats;
static uint64_t skinHandles[64]{};static unsigned skinHandleCount=0;
static Bone* volatile ownerBones=nullptr;
static bool installed=false;
static thread_local Frame render;
static thread_local DrawRecoil recoilDraw;
static thread_local unsigned recoilReports=0;
static thread_local bool ready=false,eye=false,renderThread=false;

static thread_local Matrix scopeCorrection=Identity();
static thread_local bool scopeCorrected=false;
static thread_local fc2vr::virtual_gunstock::Filter stockFilter;
static thread_local Vec3 scopeShift{};
static thread_local void* scopeCorrectionWeapon=nullptr;
struct ScopeCapture {
    bool active=false;uintptr_t skeleton=0,graphics=0;void* weapon=nullptr;
    fc2vr::authority::Stamp source{};uint64_t skin[128]{};unsigned skins=0;
};
static thread_local ScopeCapture scopeCapture;
using CaptureProvider=fc2vr::physical_scope::ProviderLease<48*48>;
// This buffer is large; only the renderer that actually captures a scope needs it.
static constexpr unsigned MaxCaptureProviders=96;
static thread_local std::unique_ptr<CaptureProvider[]> captureProviders;
static thread_local unsigned captureProviderCount=0;
struct DeltaCache {
    uint64_t body=0;
    Matrix delta[3]{},world[3]{},rightNeutral{},kickWorld{},kickModel{};
    unsigned computed=0,valid=0;
    bool recoilReady=false;
};
static thread_local DeltaCache cached[History];static thread_local unsigned cacheNext=0;
static volatile LONG workerSeen=0,workerMatched=0,skinDraws=0,worldSeen=0,worldMatched=0,worldDraws=0;
static volatile LONG supportedDraws=0,mapDraws=0,worldHandDraws[2]{};
static volatile LONG phoneDraws=0,gadgetDraws=0,boatLeftDraws=0;
static uintptr_t VA(uintptr_t va) { return gameaddr::LocalAddress(g_base,uint32_t(va)); }
// Native addresses are immutable for this module's lifetime. Resolve only after
// exact image verification, before publishing hooks to rendering/worker threads.
struct NativeSites {
    uintptr_t skinPool=0,primitivePool=0,worldPool=0,overlayPool=0,overlayCaller=0;
    uintptr_t worldCaller[4]{},worldSlot=0;
};
static NativeSites sites;
static bool ResolveSites() {
    if(!g_base || !gameaddr::Verified()) return false;
    const NativeSites next{VA(0x10EF0720),VA(0x10EEF898),VA(0x10EEF7A0),VA(0x10EEF978),VA(0x103A386A),
        {VA(0x103BAE26),VA(0x103BB2D3),VA(0x103B860F),VA(0x103B989A)},VA(0x10EEEF10)};
    if(!next.skinPool || !next.primitivePool || !next.worldPool || !next.overlayPool || !next.overlayCaller
        || !next.worldSlot) return false;
    for(auto caller:next.worldCaller) if(!caller) return false;
    sites=next;return true;
}
static Matrix Read(const void* pointer) { Matrix m;memcpy(m.data(),pointer,64);return m; }
static Matrix Affine(Matrix m) { m[3]=m[7]=m[11]=0;m[15]=1;return m; }
static bool Near(const Matrix& a,const Matrix& b,float translation=0.00001f) {
    for(unsigned i=0;i<16;++i) {
        const float tolerance=i>=12 && i<15 ? translation : 0.00001f;
        if(!std::isfinite(a[i])||!std::isfinite(b[i])||fabsf(a[i]-b[i])>tolerance) return false;
    }
    return true;
}
static Matrix ControllerAt(const Frame& f,int side,Vec3 origin) {
    if(side<2) return Controller(f.game,Read3(side?f.aimR:f.laimR),Read3(side?f.aimU:f.laimU),
        Read3(side?f.aimB:f.laimB),Read3(side?f.gripO:f.lgripO),origin);
    // The same heading as native shoulders, hips and foot planting. A downward
    // head pitch cannot change the torso's render correction or its handedness.
    if(!detail::Finite(Read3(f.headF)) || (f.bodyHeadingValid && !std::isfinite(f.TorsoYaw()))) return detail::Invalid();
    if(!f.bodyHeadingValid) {
        float legacyYaw=0;
        if(!fc2vr::body_yaw::HeadYaw(f.headF[0],f.headF[2],legacyYaw)) return detail::Invalid();
    }
    const auto forward=fc2vr::body_yaw::TorsoForward(f.bodyHeadingValid,f.TorsoYaw(),f.headF);
    const float x=forward.x,z=forward.z;
    Vec3 anchor;
    if(!TorsoAnchor(f,anchor)) return detail::Invalid();
    return Controller(f.game,{-z,0,x},{0,1,0},{-x,0,-z},anchor,origin);
}
static bool ControllersAt(const Frame& f,const SupportHold& hold,Vec3 origin,Matrix out[3]) {
    out[0]=ControllerAt(f,0,origin);out[1]=ControllerAt(f,1,origin);out[2]=ControllerAt(f,2,origin);
    if(!f.twoHand) {
        if(hold.mode==SupportMode::Charging && (hold.chargingTrigger?f.lTrigger:f.lSqueeze)>.35f) {
            // Once the wrist is fully on the rail, both move with the gun.
            if(hold.chargingBlend>=1)out[0]=out[1];
            return true;
        }
        return hold.mode==SupportMode::None;
    }
    return hold.mode!=SupportMode::None && SupportedControllers(out[1],out[0],hold,out[1],out[0]);
}
static bool ModeAllowed(const Frame& f) {
    if(freecam::Active() || controls::VehicleMode() || controls::LoadingControls()) return false;
    if(f.phone) return controls::PhoneOut() && !f.map && !f.weapon && !f.twoHand
        && (controls::NormalControls() || controls::MapControls());
    if(controls::PhoneOut()) return false;
    return f.map ? (controls::MapControls() || controls::HandPresentationControls())
        && controls::MapPresentation() && !f.twoHand : controls::HandPresentationControls();
}
static bool Equivalent(const Source& a,const Source& b,int attachmentSide=-1) {
    if(attachmentSide<0 || attachmentSide==2) {
        if(a.quietTorso!=b.quietTorso || (a.quietTorso&&!Near(a.torsoCorrection,b.torsoCorrection))) return false;
    }
    if(attachmentSide==2) return a.skeleton==b.skeleton && a.graphics==b.graphics
        && a.frame.roomEpoch==b.frame.roomEpoch && Near(a.root,b.root)
        && Near(ControllerAt(a.frame,2,{}),ControllerAt(b.frame,2,{}));
    if(a.frame.tillerPinned!=b.frame.tillerPinned || a.frame.weapon!=b.frame.weapon || a.frame.boatDriver!=b.frame.boatDriver
        || a.frame.roomEpoch!=b.frame.roomEpoch || !Near(a.root,b.root)
        || a.rightWristPinned!=b.rightWristPinned
        || a.frame.map!=b.frame.map || a.frame.phone!=b.frame.phone || a.frame.twoHand!=b.frame.twoHand || a.support.mode!=b.support.mode
        || a.support.chargingBlend!=b.support.chargingBlend || a.support.chargingTrigger!=b.support.chargingTrigger
        || a.support.trackedForegripValid!=b.support.trackedForegripValid
        || a.frame.runtimePalm[0]!=b.frame.runtimePalm[0] || a.frame.runtimePalm[1]!=b.frame.runtimePalm[1]) return false;
    {
        if(a.contact.valid!=b.contact.valid) return false;
        if(a.contact.valid) {
            if(a.contact.snapshot.revision!=b.contact.snapshot.revision
                ||a.contact.snapshot.sweepValid!=b.contact.snapshot.sweepValid) return false;
            const Vec3 ac[]={a.contact.palmInLeft,a.contact.correction,a.contact.snapshot.previousPalm,a.contact.push},
                bc[]={b.contact.palmInLeft,b.contact.correction,b.contact.snapshot.previousPalm,b.contact.push};
            for(int i=0;i<4;++i) {const auto d=fc2vr::tracking::Subtract(ac[i],bc[i]);
                if(!detail::Finite(d)||fc2vr::tracking::DotProduct(d,d)>1e-10f) return false;}
        }
    }
    const Vec3 av[]={a.support.pivot,a.support.foregrip,a.support.trackedForegrip},
        bv[]={b.support.pivot,b.support.foregrip,b.support.trackedForegrip};
    for(int i=0;i<(a.support.trackedForegripValid?3:2);++i) {
        const auto d=fc2vr::tracking::Subtract(av[i],bv[i]);
        if(!detail::Finite(d)||fc2vr::tracking::DotProduct(d,d)>1e-10f) return false;
    }
    // Whole-skeleton buffers require all three sources to agree. A rigid map,
    // GPS or marker uses only its owning controller; motion of the other hand
    // or torso cannot make that otherwise identical attachment ambiguous.
    for(int side=0;side<3;++side) {
        if(a.frame.boatDriver && side!=0) continue;
        if(side==0 && a.support.mode==SupportMode::Charging && a.support.chargingBlend>=1) continue;
        if(attachmentSide>=0 && !a.frame.twoHand && side!=attachmentSide) continue;
        if(!Near(ControllerAt(a.frame,side,{}),ControllerAt(b.frame,side,{}))) return false;
    }
    return true;
}
static bool PresentationOwnerMatches(const Source& s) {
    if(!s.body || !s.frame.bodyOwner.Matches(s.skeleton,s.graphics)
        || !render.bodyOwner.Matches(s.skeleton,s.graphics)) return false;
    // A real matched camera must agree with the local rig. The native-camera
    // fallback deliberately has no scene identity; keep that distinction while
    // retaining the independently proven rig for arm/object presentation.
    if(render.bonePubSkeleton || render.bonePubGraphics)
        return render.bonePubSkeleton==s.skeleton && render.bonePubGraphics==s.graphics;
    return !render.bonePubRoot && !render.bonePubSequence;
}
static bool Compatible(const Source& s, bool hudLayer=false) {
    const auto now=GetTickCount64();
    const bool sameMap=s.frame.map && render.map;
    const bool heldLeft=sameMap && (s.frame.mapLeftHeld || render.mapLeftHeld);
    const bool heldRight=sameMap && (s.frame.mapRightHeld || render.mapRightHeld);
    if(freecam::Active() || !(eye || (hudLayer && ready)) || !render.valid || !PresentationOwnerMatches(s)
        || s.frame.roomEpoch!=render.roomEpoch || s.frame.boatDriver!=render.boatDriver
        || !fc2vr::authority::Fresh(s.frame.source,render.source,now,heldLeft ? -1 : 0)) return false;
    if(s.frame.boatDriver)
        return !s.frame.tillerPinned && !render.tillerPinned && BoatFreeLeft(s.frame) && BoatFreeLeft(render) && s.frame.runtimePalm[0]==render.runtimePalm[0];
    return s.frame.weapon==render.weapon
        && s.frame.runtimePalm[0]==render.runtimePalm[0] && s.frame.runtimePalm[1]==render.runtimePalm[1]
        && s.frame.twoHand==render.twoHand && s.frame.map==render.map && s.frame.phone==render.phone && s.frame.leftValid && (render.leftValid || render.mapLeftHeld)
        && s.frame.headValid && render.headValid && !s.frame.bonePubSeat
        && (heldRight || fc2vr::authority::Fresh(s.frame.source,render.source,now,1));
}
static bool CompatibleChest(const Source& s) {
    return eye && render.valid && PresentationOwnerMatches(s)
        && s.chestLate && s.frame.roomEpoch==render.roomEpoch
        && s.frame.weapon==render.weapon && s.frame.map==render.map && s.frame.phone==render.phone
        && !s.frame.bonePubSeat && !s.frame.boatDriver && !render.boatDriver
        && s.frame.headValid && render.headValid
        && fc2vr::authority::Fresh(s.frame.source,render.source,GetTickCount64());
}
static bool Deltas(const Source& s,Matrix out[3],Matrix* worldDelta=nullptr,int attachmentSide=1,bool hudLayer=false) {
    if(attachmentSide<0 || attachmentSide>2) return false;
    const bool chestOnly=worldDelta && attachmentSide==2;
    if(chestOnly?!CompatibleChest(s):!Compatible(s,hudLayer)) return false;
    const bool boat=s.frame.boatDriver!=0;
    if(boat && worldDelta) return false;
    DeltaCache* found=nullptr;
    for(auto& entry:cached) if(entry.body==s.body) { found=&entry;break; }
    if(!found) {
        found=&cached[cacheNext++%History];*found=DeltaCache{};found->body=s.body;
        for(auto& d:found->delta) d=Identity();for(auto& d:found->world) d=Identity();
    }
    auto& entry=*found;
    const unsigned required=boat?1u:worldDelta?(1u<<attachmentSide):7u;
    if((entry.computed&required)==required) {
        if((entry.valid&required)!=required) return false;
        memcpy(out,entry.delta,sizeof entry.delta);if(worldDelta) *worldDelta=entry.world[attachmentSide];return true;
    }
    Matrix rotation=s.root;rotation[12]=rotation[13]=rotation[14]=0;
    if(boat) {
        // Compare tracking poses in the worker's seat basis. The current
        // camera may already contain another sample of the boat's movement.
        const auto old=ControllerAt(s.frame,0,{});
        const auto now=Controller(s.frame.game,Read3(render.laimR),Read3(render.laimU),
            Read3(render.laimB),Read3(render.lgripO),{});
        entry.computed|=1u;
        if(!Delta(old,now,rotation,entry.delta[0])) return false;
        entry.valid|=1u;
        memcpy(out,entry.delta,sizeof entry.delta);return true;
    }
    const Vec3 origin{s.root[12],s.root[13],s.root[14]};
    Matrix old[3],now[3];
    if(chestOnly) {
        old[2]=ControllerAt(s.frame,2,{});
        now[2]=ControllerAt(render,2,origin);
    } else if(!ControllersAt(s.frame,s.support,{},old)||!ControllersAt(render,s.support,origin,now)) return false;
    if(!chestOnly && !entry.recoilReady && recoilDraw.pitch>0 && s.frame.weapon
        && !s.rightWristPinned && !s.contact.valid && s.hand[1]>=0) {
        Matrix rightDelta,inverseRoot;
        auto wrist=s.handWorld[1];
        for(unsigned k=0;k<3;++k) wrist[12+k]-=s.root[12+k];
        if(Delta(old[1],now[1],Identity(),rightDelta) && Inverse(rotation,inverseRoot)) {
            entry.rightNeutral=Multiply(wrist,rightDelta);
            if(fc2vr::recoil::DrawRotation(recoilDraw.forward,recoilDraw.up,Read3(entry.rightNeutral.data()+12),
                recoilDraw.pitch,entry.kickWorld)) {
                entry.kickModel=Multiply(Multiply(rotation,entry.kickWorld),inverseRoot);
                entry.recoilReady=detail::Rigid(entry.kickModel);
            }
        }
    }
    if(!chestOnly && s.contact.valid) {
        if(!unjam_contact::Current(s.contact.snapshot,render)
            ||!fc2vr::unjam_pose::LatePair(s.contact.snapshot.geometry,old[1],now[1],old[0],now[0],
                s.contact.palmInLeft,s.contact.correction,s.contact.push,
                s.contact.snapshot.sweepValid?&s.contact.snapshot.previousPalm:nullptr)) return false;
    }
    if(scopeCorrected && s.frame.weapon==scopeCorrectionWeapon
        && !fc2vr::physical_scope::StabilizeControllers(now,scopeCorrection,render.twoHand,scopeShift)) return false;
    for(int side=0;side<3;++side) {
        const unsigned bit=1u<<side;
        if(!(required&bit) || (entry.computed&bit)) continue;
        entry.computed|=bit;
        if(side==1 && s.rightWristPinned) {
            entry.delta[side]=entry.world[side]=Identity();
            entry.valid|=bit;
            continue;
        }
        if(!Delta(old[side],now[side],rotation,entry.delta[side])) continue;
        if(!Delta(old[side],now[side],Identity(),entry.world[side])) continue;
        const float blend=s.support.chargingBlend;
        if(side==0 && s.support.mode==SupportMode::Charging && blend>0 && blend<1) {
            Matrix toGun,toGunWorld;
            if(!Delta(old[1],now[1],rotation,toGun) || !Delta(old[1],now[1],Identity(),toGunWorld))continue;
            entry.delta[side]=hold_detail::Blend(entry.delta[side],toGun,blend);
            entry.world[side]=hold_detail::Blend(entry.world[side],toGunWorld,blend);
        }
        if(side==2 && s.quietTorso) {
            Matrix inverseRoot;
            if(Inverse(rotation,inverseRoot)) {
                entry.delta[side]=Multiply(s.torsoCorrection,entry.delta[side]);
                const auto worldCorrection=Multiply(Multiply(inverseRoot,s.torsoCorrection),rotation);
                entry.world[side]=Multiply(worldCorrection,entry.world[side]);
            }
        }
        if(entry.recoilReady && (side==1 || (side==0 && s.frame.twoHand))) {
            entry.delta[side]=Multiply(entry.delta[side],entry.kickModel);
            entry.world[side]=Multiply(entry.world[side],entry.kickWorld);
        }
        entry.valid|=bit;
    }
    if((entry.valid&required)!=required) return false;
    memcpy(out,entry.delta,sizeof entry.delta);if(worldDelta) *worldDelta=entry.world[attachmentSide];return true;
}
static void ReportRecoilDraw(const Source& source,unsigned lane) {
    if(!g_c.cameraKickTrace || recoilDraw.pitch<=0 || (recoilReports&lane)) return;
    for(const auto& entry:cached) if(entry.body==source.body && entry.recoilReady && (entry.valid&2u)) {
        recoilReports|=lane;
        if(g_c.cameraKickTrace!=1 || !g_diagLog) return;
        const auto wrist=Multiply(entry.rightNeutral,entry.kickWorld);
        const auto gap=fc2vr::tracking::Subtract(Read3(wrist.data()+12),Read3(entry.rightNeutral.data()+12));
        LOG("recoil draw: frame=%llu %s pitch=%.2f wristShift=%.3fmm",
            (unsigned long long)render.frameSequence,lane==1?"wrist skin":"weapon model",
            fc2vr::recoil::RotationDegrees(entry.kickWorld),1000.f*std::sqrt(fc2vr::tracking::DotProduct(gap,gap)));
        return;
    }
}
static uint8_t* Entity(uint8_t* gfx) {
    if(!gfx || IsBadReadPtr(gfx+8,4)) return nullptr;
    auto handle=*(uint8_t**)(gfx+8);
    return handle && !IsBadReadPtr(handle+12,4) ? *(uint8_t**)(handle+12) : nullptr;
}
static bool Dirty(uint8_t* provider) {
    if(!provider || IsBadReadPtr(provider+0x24,5)) return false;
    auto bits=*(uint64_t**)(provider+0x24);const unsigned bit=provider[0x28];
    if(bit>=64 || !bits || IsBadWritePtr(bits,8)) return false;
    *bits|=uint64_t(1)<<bit;return true;
}
static bool CaptureSkin(const uint64_t* handle) {
    if(!scopeCapture.active||!handle||IsBadReadPtr(handle,8))return false;
    for(unsigned i=0;i<scopeCapture.skins;++i)if(scopeCapture.skin[i]==*handle)return true;
    return false;
}
static bool CaptureSource(const Source& source) {
    return scopeCapture.active && source.skeleton==scopeCapture.skeleton && source.graphics==scopeCapture.graphics
        && source.frame.weapon==scopeCapture.weapon
        && fc2vr::authority::Fresh(source.frame.source,scopeCapture.source,GetTickCount64(),1);
}
static void MaskCaptureProvider(uint8_t* provider,unsigned size) {
    if(!scopeCapture.active||!provider||!size||size>48*48
        ||IsBadReadPtr(provider,0x30+size)||IsBadWritePtr(provider+0x30,size)||!Dirty(provider))return;
    CaptureProvider* lease=nullptr;
    for(unsigned i=0;i<captureProviderCount;++i)if(captureProviders[i].identity.provider==reinterpret_cast<uintptr_t>(provider)){lease=&captureProviders[i];break;}
    if(!lease) {
        if(captureProviderCount==MaxCaptureProviders)return;
        lease=&captureProviders[captureProviderCount++];
        *lease={};
    }
    lease->Mask({reinterpret_cast<uintptr_t>(provider),*(uintptr_t*)provider,
        *(uintptr_t*)(provider+0x24),provider[0x28],size},provider+0x30);
}
static void Record(unsigned kind,uint8_t* provider,const Source& s,const Matrix* delta,int side=-1) {
    if(!g_captureActive || !g_captureRecord || !g_captureActive()) return;
    struct Record { uint32_t version,kind,provider,reserved;uint64_t frame,sourceFrame,body;float root[16],delta[48]; } r{};
    r.version=1;r.kind=kind;r.provider=(uint32_t)(uintptr_t)provider;
    r.reserved=(s.frame.twoHand?1u:0u)|(s.frame.map?2u:0u)|(side==0?4u:0u);
    r.frame=render.frameSequence;r.sourceFrame=s.frame.frameSequence;r.body=s.body;
    memcpy(r.root,s.root.data(),64);memcpy(r.delta,delta,192);
    g_captureRecord('L',&r,sizeof r);
}
using Get_t=uint8_t* (__fastcall *)(void*,void*,const uint64_t*);
using SkinWorker_t=void (__cdecl *)(Matrix*,const Bone*,const Matrix*,const int32_t*,unsigned,bool);
using SkinFill_t=void (__fastcall *)(uint8_t*,void*,const uint64_t*,const uint8_t*);
using Cache_t=uint8_t* (__fastcall *)(uint8_t*,void*,const uint64_t*);
using Publish_t=void (__fastcall *)(uint8_t*,void*);
static Get_t originalGet=nullptr;static SkinWorker_t originalWorker=nullptr;
static SkinFill_t originalFill=nullptr;static Cache_t originalCache=nullptr;static Publish_t originalPublish=nullptr;
static Get_t writeGet=nullptr;

// Crossbow render meshes are skinned. Prove their FRAME model against the
// actual worker output, instead of borrowing an independently sampled pose.
static bool WeaponSkinHandles(uint64_t* output,unsigned& count) {
    count=0;if(!g_wGfx||IsBadReadPtr(g_wGfx+0x120,8))return false;
    auto entries=*(uint8_t***)(g_wGfx+0x120);const unsigned n=*(unsigned*)(g_wGfx+0x124);
    if(!entries||!n||n>64||IsBadReadPtr(entries,n*4))return false;
    for(unsigned i=0;i<n;++i) {
        if(!entries[i]||IsBadReadPtr(entries[i]+0xc,8))return false;
        output[count++]=*(uint64_t*)(entries[i]+0xc);
    }
    return true;
}
// Native attachment bones stay in gameplay-role order. Only the local player's
// skin palette consumes the opposite anatomical joint. A matched finger keeps
// its source wrist pivot, so curling it cannot move the sight, bolt or magazine.
struct HandSkin {
    Bone* worker=nullptr;
    uint32_t count=0;
    int partner[MaxBones]{}, wrist[MaxBones]{};
    int role[MaxBones]{};
    Vec3 lateral[2]{};
    int wristIndex[2]{};
    Matrix wristModel[2]{},gloveWrist[2]{};
    bool mapSocket[2]{};
    std::bitset<MaxBones> wheelBones;
    Matrix wheelModel[MaxBones]{};
};
static HandSkin handSkin;
static std::atomic<const Bone*> skinRigOwner{nullptr};

static void SetSkinRig(Bone* worker,Bone* bones,int n) {
    auto& rig=handSkin;
    rig={};
    if(!worker || n<=0 || n>int(MaxBones)) return;
    std::fill_n(rig.partner,n,-1);
    std::fill_n(rig.wrist,n,-1);
    auto pair=[&](int l,int r,bool fingers=false) {
        if(l<0 || r<0 || l>=n || r>=n || l==r) return;
        rig.partner[l]=r;rig.partner[r]=l;rig.role[l]=1;rig.role[r]=0;
        if(fingers){rig.wrist[l]=g_slot[12];rig.wrist[r]=g_slot[20];}
    };
    const int wristL=g_slot[20],wristR=g_slot[12];
    int left[15],right[15];
    if(wristL<0 || wristR<0 || wristL>=n || wristR>=n
        || !MatchPlayerFingers(bones,n,wristL,0,left) || !MatchPlayerFingers(bones,n,wristR,1,right)) return;
    pair(g_slot[19],g_slot[15]);pair(g_slot[18],g_slot[14]);pair(g_slot[17],g_slot[13]);
    pair(wristL,wristR,true);
    for(int i=0;i<15;++i) pair(left[i],right[i],true);
    // The remaining skin weights are spread over four forearm twists, two
    // upper-arm twists and an elbow follower on each side of the player rig.
    // All four forearm twists share one parent. Parent-only matching leaves
    // the sleeve stretched across the player when the wrists exchange roles.
    constexpr uint32_t twists[][2]={
        {0x42867873,0xc5b955ef},{0x9d57f549,0xcb2294a2},
        {0xb8c10abf,0x3ffe2723},{0xc9df36d4,0x9faa573f},
        {0x1fb7f041,0x2839bed0},{0x57f85f4e,0x607611df},
        {0x9fdfd67e,0xa83e31ed}
    };
    for(unsigned t=0;t<std::size(twists);++t) {
        int ids[2]={-1,-1};
        for(int i=0;i<n;++i) for(int side=0;side<2;++side) if(bones[i].hash==twists[t][side]) {
            if(ids[side]>=0)return;
            ids[side]=i;
        }
        if(ids[0]<0 || ids[1]<0) return;
        for(int side=0;side<2;++side) {
            const int target=t<4 || t==6 ? g_slot[side?13:17] : g_slot[side?14:18];
            if((t==6?g_follow[ids[side]]:bones[ids[side]].parent)!=target)return;
        }
        pair(ids[0],ids[1]);
    }
    rig.worker=worker;rig.count=n;rig.wristIndex[0]=wristL;rig.wristIndex[1]=wristR;
    LOG("handedness: local skin paired joints=%d bones=%d",int(std::count_if(rig.partner,rig.partner+n,[](int b){return b>=0;})),n);
}
static inline void UpdateHandSkin(Bone* worker,Bone* bones,int n,const Frame& f,const M4& invRoot,
                                  const M4* wheel,const std::bitset<512>& wheelBones) {
    if(!installed || !f.leftHanded) return;
    Lock();
    if(handSkin.worker!=worker || handSkin.count!=unsigned(n)) SetSkinRig(worker,bones,n);
    if(handSkin.worker) {
        handSkin.wheelBones=wheelBones;
        if(wheel && wheelBones.any()) for(int i=0;i<n;++i) if(wheelBones.test(i) && handSkin.partner[i]>=0) {
            const auto model=Mul(wheel[i],invRoot);
            handSkin.wheelModel[i]=Affine(Read(model.m));
        }
        const bool paperMap=f.map && controls::LocalMapControls() && !controls::MonocularOut()
            && !controls::VehicleMode() && !controls::LoadingControls() && !controls::MenuControls();
        for(int role=0;role<2;++role) {
            const auto axis=f.game.Direction(Read3(role?f.aimR:f.laimR));
            auto column=[&](int i) {return axis.x*invRoot.m[0][i]+axis.y*invRoot.m[1][i]+axis.z*invRoot.m[2][i];};
            Vec3 normal{column(0),column(1),column(2)};
            const float length=std::sqrt(DotProduct(normal,normal));
            if(length>.0001f) normal=Scale(normal,1.f/length);
            handSkin.lateral[role]=normal;
            auto* model=bones[handSkin.wristIndex[role]].model;
            const auto wrist=Affine(Read(model));
            handSkin.gloveWrist[role]=wrist;
            handSkin.mapSocket[role]=false;
            const auto& plane=mapGrip[role];
            const bool tracked=role ? f.handAuthority && !f.handSynth : f.leftAuthority && !f.leftSynth;
            if(paperMap && tracked && plane.owner && plane.owner==g_playerEntR && GetTickCount()-plane.tick<200
                && detail::Rigid(wrist) && DotProduct(normal,normal)>.99f) {
                // Only the attachment socket moves. Fingers, sleeve and IK keep the tracked
                // glove. All native display children, objective markers and HUD share the socket.
                const auto socket=Multiply(Multiply(plane.reflection,wrist),GripReflection(Read3(model+12),normal));
                if(detail::Rigid(socket)) {
                    for(int row=0;row<4;++row) memcpy(model+row*4,socket.data()+row*4,3*sizeof(float));
                    handSkin.mapSocket[role]=true;
                }
            }
            handSkin.wristModel[role]=Affine(Read(model));
        }
    }
    skinRigOwner.store(handSkin.worker);
    Unlock();
}
static int PresentedBone(const Bone* bones,int bone) {
    if(handSkin.worker!=bones || bone<0 || unsigned(bone)>=handSkin.count || handSkin.partner[bone]<0) return bone;
    return handSkin.partner[bone];
}
static void ApplyHandSkin(Matrix* dst,const Bone* bones,const Matrix* bind,const int32_t* remap,unsigned count,bool skipBind) {
    for(unsigned i=0;i<count;++i) {
        const int id=remap[i],from=PresentedBone(bones,id);
        if(from==id)continue;
        if(handSkin.wheelBones.test(id)) {
            const auto& pose=handSkin.wheelModel[id];
            dst[i]=skipBind?pose:Multiply(Affine(bind[i]),pose);
            continue;
        }
        Matrix pose=Affine(Read(bones[from].model));
        const int wrist=handSkin.wrist[id],role=handSkin.role[id];
        const auto* wristPose=wrist<0 ? nullptr : bones[wrist].model;
        if(wristPose && handSkin.mapSocket[role]) {
            wristPose=handSkin.gloveWrist[role].data();
            if(wrist==from) pose=handSkin.gloveWrist[role];
        }
        const Vec3 pivot=Read3(wristPose?wristPose+12:pose.data()+12);
        const auto axis=handSkin.lateral[role];
        if(!detail::Finite(axis) || DotProduct(axis,axis)<.99f)continue;
        pose=MirrorSkinJoint(pose,pivot,axis);
        dst[i]=skipBind?pose:Multiply(Affine(bind[i]),pose);
    }
}
static void __cdecl Worker(Matrix* dst,const Bone* bones,const Matrix* bind,const int32_t* remap,unsigned count,bool skipBind) {
    originalWorker(dst,bones,bind,remap,count,skipBind);
    if(freecam::Active()) return;
    if(!installed || !bones || !count || count>MaxSkin || !dst || !remap) return;
    if(bones!=ownerBones && bones!=comfort_skin::owner.load() && (!fc2vr::handedness::LeftHanded() || bones!=skinRigOwner.load())) return;
    InterlockedIncrement(&workerSeen);
    if(IsBadReadPtr(dst,count*64)||IsBadReadPtr(remap,count*4)||(!skipBind && (!bind||IsBadReadPtr(bind,count*64)))) return;
    Lock();const Pose* match=nullptr;bool ambiguous=false;
    for(unsigned p=0;p<History;++p) {
        const auto& candidate=poses[(poseNext+History-1-p)%History];
        if(candidate.workerBones!=bones || !candidate.count) continue;
        bool equal=true;
        for(unsigned i=0;i<count && equal;++i) {
            const int b=remap[i];
            if(b<0 || unsigned(b)>=candidate.count) { equal=false;break; }
            // Match BOTH the consumed model and produced skin matrix. A worker
            // overlapping a newer animation cannot inherit its source stamp.
            if(!Near(Affine(Read(bones[b].model)),candidate.models[b])) { equal=false;break; }
            const auto expected=skipBind ? candidate.models[b] : Multiply(Affine(bind[i]),candidate.models[b]);
            equal=Near(Affine(dst[i]),expected,0.00003f);
        }
        if(!equal) continue;
        if(match && !Equivalent(match->source,candidate.source)) { ambiguous=true;break; }
        if(!match) match=&candidate;
    }
    const bool mirror=fc2vr::handedness::LeftHanded() && handSkin.worker==bones
        && Near(Affine(Read(bones[handSkin.wristIndex[1]].model)),handSkin.wristModel[1])
        && Near(Affine(Read(bones[handSkin.wristIndex[0]].model)),handSkin.wristModel[0]);
    if(mirror) ApplyHandSkin(dst,bones,bind,remap,count,skipBind);
    const auto& body=comfort_skin::published;
    const bool poseBody=bones==comfort_skin::owner.load() && bones==body.worker
        && GetTickCount()-body.tick<150 && (fc2vr::prone::hideBody || fc2vr::prone::Active());
    auto bodyBone=[&](int id) {return poseBody && unsigned(id)<body.count && body.body[id];};
    if(poseBody) for(unsigned i=0;i<count;++i) if(bodyBone(remap[i])) {
        const auto model=Affine(Read(body.model[remap[i]].m));
        dst[i]=(skipBind || body.hidden) ? model : Multiply(Affine(bind[i]),model);
    }
    if(match && !ambiguous) {
        auto& saved=skins[skinNext++%Resources];saved.source=match->source;saved.output=dst;saved.count=count;
        memcpy(saved.raw,dst,count*64);
        saved.prone=poseBody && body.low;
        if(saved.prone) for(unsigned i=0;i<count;++i)
            saved.clothing[i]=unsigned(remap[i])<body.count ? body.clothing[remap[i]] : fc2vr::prone::Joint::Other;
        for(unsigned i=0;i<count;++i) saved.side[i]=bodyBone(remap[i]) ? -1 : match->side[mirror?PresentedBone(bones,remap[i]):remap[i]];
        InterlockedIncrement(&workerMatched);
    }
    Unlock();
}
// Called only with g_cs held. Full resource handle comes from the local gfx;
// raw pointer AND raw bytes identify the queued worker output version.
static const Skin* FindSkin(const uint64_t* handle) {
    if(!handle || IsBadReadPtr(handle,8)) return nullptr;
    const uint64_t id=*handle;bool owned=false;
    for(unsigned i=0;i<skinHandleCount;++i) owned=owned || skinHandles[i]==id;
    if(!owned) return nullptr;
    auto resource=originalGet((void*)sites.skinPool,nullptr,handle);
    if(!resource || IsBadReadPtr(resource+4,8)) return nullptr;
    const auto data=*(Matrix**)(resource+4);const unsigned count=*(unsigned*)(resource+8);
    if(!data || !count || count>MaxSkin || IsBadReadPtr(data,count*64)) return nullptr;
    const Skin* match=nullptr;
    for(unsigned i=0;i<Resources;++i) {
        const auto& s=skins[(skinNext+Resources-1-i)%Resources];
        if(s.output==data && s.count==count && Compatible(s.source) && !memcmp(s.raw,data,count*64)) {
            if(match && !Equivalent(match->source,s.source)) return nullptr;
            if(!match) match=&s;
        }
    }
    return match;
}
static uint8_t* __fastcall Cache(uint8_t* self,void* edx,const uint64_t* subset) {
    auto provider=originalCache(self,edx,subset);
    if(!installed || !provider || !self || IsBadReadPtr(self+4,8) || IsBadWritePtr(provider+0x940,1)) return provider;
    Lock();const uint64_t handle=*(uint64_t*)(self+4);
    // Also refill on disabled/non-eye draws: a cached visual correction must
    // never survive a switch to menus, scopes or tracking loss.
    for(unsigned i=0;i<skinHandleCount;++i) if(skinHandles[i]==handle) { provider[0x940]=1;break; }
    if(CaptureSkin(&handle))provider[0x940]=1;
    Unlock();
    if (dlss_skin::InEye() && subset)
        dlss_skin::Provider(reinterpret_cast<uintptr_t>(provider), handle, *subset,
                            provider[0x940] ? nullptr : provider + 0x30);
    return provider;
}
static void __fastcall Fill(uint8_t* self,void* edx,const uint64_t* handle,const uint8_t* remap) {
    originalFill(self,edx,handle,remap);
    struct CaptureFill {
        uint8_t* provider;
        ~CaptureFill() {
            if (provider && dlss_skin::InEye())
                dlss_skin::ProviderFilled(reinterpret_cast<uintptr_t>(provider), provider + 0x30);
        }
    } capture{self};
    if((!eye&&!scopeCapture.active) || !self || !remap || IsBadReadPtr(remap,8)) return;
    const auto indices=*(uint16_t**)remap;const unsigned count=*(unsigned*)(remap+4);
    if(!indices || !count || count>48 || IsBadReadPtr(indices,count*2) || IsBadWritePtr(self+0x30,count*48)) return;
    if(CaptureSkin(handle)){MaskCaptureProvider(self,count*48);return;}
    Lock();const auto saved=FindSkin(handle);Matrix delta[7];for(auto& d:delta)d=Identity();
    const bool low=saved && saved->prone && fc2vr::prone::Active();
    using fc2vr::prone::Gear;
    const auto gear=low ? fc2vr::prone::ProneGear(saved->clothing,saved->count,indices,count) : Gear::Keep;
    if(low && (gear==Gear::Holster ||
        fc2vr::prone::ClothingOnly(saved->clothing,saved->count,indices,count)) && Dirty(self)) {
        // Collapse only this local upper-body subset. Cache() forces a native
        // refill on the next draw, including the first frame back in crouch.
        memset(self+0x30,0,count*48);
        static LONG reported=0;
        const LONG bit=gear==Gear::Holster?2:1;
        if(!(InterlockedOr(&reported,bit)&bit)) LOG("comfort: prone %s subset hidden (%u joints)",bit==2?"holster":"chest/neck",count);
        Unlock();return;
    }
    if(saved && Deltas(saved->source,delta)) {
        const bool boat=saved->source.frame.boatDriver!=0;
        Packed output[48];bool valid=true,corrected=false,rightHand=false;
        for(int arm=0;arm<2;++arm) if(saved->source.arms[arm].valid)
            valid=valid&&ArticulateArm(saved->source.arms[arm],delta[2],delta[arm],delta[3+2*arm],delta[4+2*arm]);
        for(unsigned i=0;i<count && valid;++i) {
            const unsigned index=indices[i];if(index>=saved->count) { valid=false;break; }
            const int side=saved->side[index];
            if(boat && side!=0 && side!=3 && side!=4) {
                memcpy(output[i].data(),self+0x30+i*48,48);
                continue;
            }
            Packed native{};valid=Pack(Affine(saved->raw[index]),native);output[i]=native;
            if(side>6||(side>=3&&!saved->source.arms[(side-3)/2].valid)){valid=false;break;}
            if(valid && side>=0) {valid=ApplyPacked(native,delta[side],output[i]);corrected=true;rightHand|=side==1;}
        }
        if(valid && (!boat || corrected) && Dirty(self)) {
            memcpy(self+0x30,output,count*48);InterlockedIncrement(&skinDraws);Record(1,self,saved->source,delta);
            if(rightHand)ReportRecoilDraw(saved->source,1);
            if(boat) InterlockedIncrement(&boatLeftDraws);
            if(saved->source.frame.twoHand) InterlockedIncrement(&supportedDraws);
            if(saved->source.frame.map) InterlockedIncrement(&mapDraws);
            if(saved->source.frame.phone) InterlockedIncrement(&phoneDraws);
        }
    }
    // Keep the glove transforms after native and late wrist corrections.
    if((gear==Gear::VestWithGloves || gear==Gear::ScarfWithBandage) && Dirty(self)) {
        const bool scarf=gear==Gear::ScarfWithBandage;
        for(unsigned i=0;i<count;++i) {
            const auto joint=saved->clothing[indices[i]];
            if(!(scarf ? fc2vr::prone::BandageJoint(joint) : joint==fc2vr::prone::Joint::Hand))
                memset(self+0x30+i*48,0,48);
        }
        static LONG reported=0;
        const LONG bit=scarf?2:1;
        if(!(InterlockedOr(&reported,bit)&bit))
            LOG("comfort: prone %s",scarf?"scarf hidden, left bandage retained":"vest hidden, glove joints retained");
    }
    Unlock();
}
#include "arms_overlay.inl"
// Match the queued native part by resource handle AND exact publication.
// Only change a draw provider, never the inventory or attachment transform.
struct PronePart {
    uint64_t handle; Matrix raw; Vec3 fraction;
    uintptr_t owner; DWORD tick; int bone;
};
static PronePart proneParts[128]{};
static unsigned proneNext=0;
static void CaptureProneParts(uint8_t* gfx,int bone){
    auto parts=*(uint8_t***)(gfx+0x30);const unsigned count=*(unsigned*)(gfx+0x34);
    if(!parts||!count||count>32||IsBadReadPtr(parts,count*4))return;
    for(unsigned i=0;i<count;++i){
        auto part=parts[i];if(!part||IsBadReadPtr(part+0x34,4))continue;
        auto proxy=*(uint8_t**)(part+0x34);if(!proxy||IsBadReadPtr(proxy+0x1c,8))continue;
        auto primitive=writeGet((void*)sites.primitivePool,nullptr,(uint64_t*)(proxy+0x1c));
        if(!primitive||IsBadReadPtr(primitive+0x70,8))continue;
        const auto handle=*(uint64_t*)(primitive+0x70);
        if(!handle)continue;
        auto resource=writeGet((void*)sites.worldPool,nullptr,&handle);
        if(!resource||IsBadReadPtr(resource+0x10,0x4c))continue;
        PronePart record{handle,Affine(Read(resource+0x10)),Read3((float*)(resource+0x50)),
            uintptr_t(g_playerGfx),GetTickCount(),bone};
        Lock();proneParts[proneNext++%128]=record;Unlock();
    }
}
static void __fastcall Publish(uint8_t* gfx,void* edx) {
    if(freecam::Active()) {originalPublish(gfx,edx);return;}
    if(gfx==g_wGfx)physical_scope_native::Maintain(reinterpret_cast<uintptr_t>(g_curWeapon),reinterpret_cast<uintptr_t>(gfx));
    const auto hood=PublishRepairHoodParts(gfx);
    special_reload::PublishMortarPose(gfx);
    cockpit_wheel::Present(gfx,edx,originalPublish);
    CompleteRepairHoodParts(gfx,hood);
    if(!installed || !writeGet || !gfx) return;
    const bool map=controls::MapPresentation() && controls::MapControls() && !controls::PhoneOut() && !controls::VehicleMode();
    // The local hand attachment follows the same handset state as the wrist.
    const bool phone=controls::PhoneOut() && !controls::MapOpen() && !g_curWeapon;
    const bool gadget=(!g_curWeapon || native_throw::OwnedGraphics(gfx)) && !controls::VehicleMode() && !controls::LoadingControls()
        && (controls::NormalControls() || phone);
    const auto* heldMortarRound=special_reload::HeldMortarRound(gfx);
    const bool holster=gfx!=g_wGfx && fc2vr::handedness::LeftHanded() && fc2vr::stowed_graphics::Contains(gfx);
    const bool lowBody=fc2vr::prone::Active() && !controls::LoadingControls() && !controls::VehicleMode()
        && gfx!=g_playerGfx && gfx!=g_wGfx;
    const bool onlyProne=!holster && !map && !gadget && !heldMortarRound && (gfx!=g_wGfx || !g_curWeapon)
        && HeldLauncherRig()==fc2vr::launchers::Rig::None && !HeldCrossbowRig();
    if(!lowBody && onlyProne)return;
    if(IsBadReadPtr(gfx,0x1B0)) return;
    InterlockedIncrement(&worldSeen);
    auto* playerGfx=(uint8_t*)g_playerGfx;
    auto ent=Entity(gfx);auto player=Entity(playerGfx);
    if(!ent || !player || IsBadReadPtr(ent+0x78,4)) return;
    auto attachment=*(uint8_t**)(ent+0x78);
    if(!attachment || IsBadReadPtr(attachment,0xC0)) return;
    auto parentHandle=*(uint8_t**)(attachment+0x18);
    if(!parentHandle || IsBadReadPtr(parentHandle+12,4)) return;
    const bool direct=*(uint8_t**)(parentHandle+12)==player;
    const int bone=*(int*)(attachment+0x1C);
    if(fc2vr::prone::StowedPart(lowBody,direct,gfx==g_wGfx,bone,g_slot[0])){
        CaptureProneParts(gfx,bone);
        return;
    }
    if(onlyProne)return;
    const bool mortarRound=direct && attachment==heldMortarRound && bone==g_slot[20];
    const bool launcherRound=!direct && LoadedLauncherRound(*(uint8_t**)(parentHandle+12),bone);
    const bool crossbowRound=!direct && LoadedCrossbowRound(gfx,*(uint8_t**)(parentHandle+12),bone);
    const bool loadedRound=launcherRound||crossbowRound;
    if(!direct && !map && !loadedRound)return;
    if(holster && !direct)return;
    if(loadedRound) {Lock();QueueGadgetDepth(gfx,ent);Unlock();}
    const auto hand=Affine(Read(attachment+0x40)),offset=Affine(Read(attachment+0x80)),world=Affine(Read(gfx+0x170));
    const bool weaponParts=direct&&gfx==g_wGfx&&g_curWeapon;
    auto referenceHand=hand;
    if(mortarRound) {
        // The two shell meshes share a model basis. Match the actual wrist
        // independently of the shell transform produced by the stock handoff.
        Bone* bones=nullptr;int count=0;
        if(!native_throw::Rig(bones,count) || bone<0 || bone>=count || IsBadReadPtr(playerGfx+0x170,64))return;
        referenceHand=Multiply(Affine(Read(bones[bone].model)),Affine(Read(playerGfx+0x170)));
    }
    const bool worldMatches=mortarRound || (!IsBadReadPtr(ent+0x30,64)
        && Near(Affine(Read(ent+0x30)),world,0.0005f) && Near(Multiply(offset,hand),world,0.0005f));
    if(!worldMatches&&!weaponParts)return;
    AttachmentSource nested{};
    if(!direct && !MapChildAttachment(ent,hand,nested,loadedRound))return;
    const auto gpsSeat=(!direct && map && !loadedRound) ? HandheldMarkerSeat(nested,world) : Vec3{};
    auto parts=*(uint8_t***)(gfx+0x30);const unsigned count=*(unsigned*)(gfx+0x34);
    if(!parts || !count || count>32 || IsBadReadPtr(parts,count*4)) return;
    Lock();const Source* match=nullptr;const Source* support=nullptr;bool ambiguous=false;int side=-1;
    if(!direct) { match=&nested.source;side=nested.side; }
    for(unsigned p=0;direct && p<History;++p) {
        const auto& pose=poses[(poseNext+History-1-p)%History];
        const auto& s=pose.source;
        if(!s.body||s.graphics!=(uintptr_t)g_playerGfx||s.frame.weapon!=g_curWeapon||s.frame.map!=map||s.frame.phone!=phone)continue;
        if(weaponParts&&!support&&bone==s.hand[1]&&s.hand[0]>=0&&s.frame.leftValid)support=&s;
        if(!worldMatches||ambiguous)continue;
        const bool stowed=native_throw::OwnedGraphics(gfx) && bone==s.chest && s.chestLate;
        const bool onBody=holster && s.frame.leftHanded && s.chestLate && bone>=0 && unsigned(bone)<pose.count
            && bone!=s.hand[0] && bone!=s.hand[1] && pose.side[bone]<=2
            && Near(Multiply(pose.models[bone],s.root),referenceHand,.0005f);
        if(holster && !onBody)continue;
        const int candidateSide=(stowed||onBody)?2:bone==s.hand[1]?1:bone==s.hand[0]?0:-1;
        if(candidateSide<0||(!onBody&&!map&&!gadget&&!mortarRound&&candidateSide!=1)
            ||(!onBody&&!Near(stowed?s.chestWorld:s.handWorld[candidateSide],referenceHand,0.0005f)))continue;
        if(match && (side!=candidateSide || !Equivalent(*match,s,side))) { ambiguous=true;continue; }
        if(!match) { match=&s;side=candidateSide; }
    }
    const bool ordinary=match&&!ambiguous;
    const auto* heldProfile=weaponParts?fc2vr::physical_scope::Find(g_typeKey):nullptr;
    if(weaponParts && ordinary && side==1 && CrossbowPresentationEnabled()
        && !IsBadReadPtr(gfx+0x100,16)) {
        const auto* bones=*(Bone**)(gfx+0x100);
        const auto n=*(int*)(gfx+0x10c);
        if(n==fc2vr::crossbow_attachment::Count && bones && !IsBadReadPtr(bones,n*sizeof(Bone))
            && fc2vr::crossbow_attachment::Model(bones,n)) {
            auto socket=Multiply(Affine(Read(bones[fc2vr::crossbow_attachment::Socket].model)),world);
            for(int i=0;i<3;++i)socket[12+i]+=.22f*socket[4+i];
            if(detail::Rigid(socket))boltSeat={*match,socket,reinterpret_cast<uintptr_t>(gfx)};
        }
    }
    if(optic_trials::ObserveLens() && heldProfile && ordinary && side==1 && !IsBadReadPtr(gfx+0x100,16)) {
        // Resolve the socket on the actual held model. A skinned mesh has no
        // rigid FRAME render part, even when every lens vertex uses that bone.
        const auto* bones=*(Bone**)(gfx+0x100);
        const unsigned n=*(unsigned*)(gfx+0x10c);
        const unsigned index=unsigned(heldProfile->frameBone);
        if(bones && index<n && n<=64 && !IsBadReadPtr(bones,n*sizeof(Bone))
            && bones[index].hash==heldProfile->frameName
            && (!heldProfile->skinned || fc2vr::crossbow_attachment::Model(bones,n))) {
            const auto frame=Multiply(Affine(Read(bones[index].model)),world);
            if(detail::Rigid(frame))
                physicalLens={*match,frame,frame,{},g_typeKey,reinterpret_cast<uintptr_t>(gfx),true,heldProfile->skinned};
        }
    }
    if(ordinary||support) {
        if(ordinary&&(map||gadget)) QueueGadgetDepth(gfx,ent);
        if(ordinary&&map&&direct) RememberMapGraphics(ent,gfx);
        // Write-side resolver is used only on the native publication thread.
        for(unsigned i=0;i<count;++i) {
            auto part=parts[i];if(!part || IsBadReadPtr(part+8,0x78)) continue;
            ReloadAmmoPresentation ammo;
            // The verified native publisher indexes gfx+0x100's 0xA0-byte
            // bones with this signed index before copying their model matrix.
            const int partBone=*(int*)(part+8);
            const bool detached=mortarRound?ordinary:launcherRound?manual_launcher::Presentation(gfx,ammo):
                support&&(manual_shotgun::PresentationPart(gfx,partBone,ammo)
                    ||manual_pistol::PresentationPart(gfx,partBone,ammo)
                    ||special_reload::PresentationPart(gfx,partBone,ammo));
            if(mortarRound && detached) {
                ammo.active=ammo.held=ammo.visible=true;
                ammo.grip=special_reload::MortarRoundGrip();
            }
            auto proxy=*(uint8_t**)(part+0x34);if(!proxy || IsBadReadPtr(proxy+0x1C,8)) continue;
            auto primitive=writeGet((void*)sites.primitivePool,nullptr,(uint64_t*)(proxy+0x1C));
            if(!primitive || IsBadReadPtr(primitive+0x70,8)) continue;
            const uint64_t handle=*(uint64_t*)(primitive+0x70);
            const bool bindWrist=!detached && weaponParts && support && !support->rightWristPinned
                && !support->contact.valid && detail::Rigid(offset);
            if(!detached&&!ordinary) {
                // A return to the gun retires the detached draw even if the
                // right-hand publication is missing on this frame.
                for(auto& prior:worlds)if(prior.handle==handle&&prior.shell.active) {
                    prior.source.frame.source={};
                    prior.shell={};
                }
                if(!bindWrist) continue;
            }
            const auto resource=writeGet((void*)sites.worldPool,nullptr,&handle);
            if(!resource || IsBadReadPtr(resource+0x10,0x4C)) continue;
            const auto raw=Affine(Read(resource+0x10));const auto fraction=Read3((float*)(resource+0x50));
            auto combined=raw;combined[12]+=fraction.x;combined[13]+=fraction.y;combined[14]+=fraction.z;
            const auto partModel=Affine(Read(part+0x40));
            if(!detached&&!Near(combined,Multiply(partModel,world),0.0005f)) continue;
            const auto wristLocal=bindWrist?Multiply(partModel,offset):Matrix{};
            const bool verifiedWrist=bindWrist && detail::Affine(wristLocal);
            if(!detached&&!ordinary&&!verifiedWrist) continue;
            if(optic_trials::ObserveLens() && ordinary && weaponParts && !detached && side==1) {
                const auto* profile=fc2vr::physical_scope::Find(g_typeKey);
                // FRAME is CRC32 of the exact authored node name. The source is
                // this same resource's final native publication, not a second
                // reconstruction from a controller or a cached rest pose.
                Matrix lensRaw=raw,lensCombined=combined;
                bool framePart=profile && !profile->skinned && partBone==profile->frameBone
                    && *(uint32_t*)(part+0x0c)==profile->frameName;
                if(framePart && detail::Rigid(lensCombined)) {
                    if(physicalLens.source.body==match->body && physicalLens.key==g_typeKey
                        && physicalLens.graphics==reinterpret_cast<uintptr_t>(gfx)) {
                        if(!Near(physicalLens.frame,lensCombined,0.0005f))physicalLens.valid=false;
                    } else physicalLens={*match,lensCombined,lensRaw,fraction,g_typeKey,reinterpret_cast<uintptr_t>(gfx),true,false};
                }
            }
            // Display markers cannot evict the accepted direct attachment path.
            auto& w=(direct||loadedRound) ? worlds[worldNext++%Resources] : markerWorlds[markerWorldNext++%MarkerResources];
            w.wristBoundOnly=!ordinary&&!detached;
            w.source=w.wristBoundOnly || (detached&&!launcherRound&&!mortarRound)?*support:*match;
            w.handle=handle;w.raw=raw;w.fraction=fraction;w.gpsSeat=gpsSeat;
            w.holsterGraphics=holster?gfx:nullptr;
            if(holster) {
                const auto& chest=match->chestWorld;
                const auto lateral=Read3(chest.data()+8);
                const auto fromChest=Subtract(Read3(world.data()+12),Read3(chest.data()+12));
                w.holsterShift=Scale(lateral,-2.f*DotProduct(fromChest,lateral));
            }
            w.side=detached?0:w.wristBoundOnly?1:side;w.nested=!direct;w.shell=ammo;
            w.weaponGraphics=verifiedWrist?gfx:nullptr;
            w.wristLocal=wristLocal;
            w.roundGraphics=launcherRound||mortarRound?gfx:nullptr;w.mortarRound=mortarRound?attachment:nullptr;
            // Detached ammo can change hand/pouch/hidden state without a
            // native part-matrix change (the animation may already have restored
            // BULLET). The latest proven publication supersedes its previous
            // visual state, even when the native world bytes are identical.
            for(auto& prior:worlds)if(&prior!=&w&&prior.handle==handle&&(w.shell.active||prior.shell.active))prior.source.body=0;
            InterlockedIncrement(&worldMatched);
            if(!direct) { const unsigned bit=MarkerBit(handle);markerMask[bit/64]|=uint64_t(1)<<(bit%64);InterlockedIncrement(&nestedMatched); }
        }
    }
    Unlock();
}
// A proven direct part can reach the draw with a different split origin or
// a small native rotation between publications. Allow half a millimetre at
// the origin and one millimetre of rotational travel at half a metre.
static bool SameRigidPart(const World& w,const Matrix& raw,Vec3 fraction) {
    using namespace fc2vr::tracking;
    for(unsigned i=0;i<12;i+=4) {
        const auto before=Read3(w.raw.data()+i),after=Read3(raw.data()+i),change=Subtract(after,before);
        if(!(DotProduct(change,change)<=.002f*.002f)
            || !(fabsf(DotProduct(before,before)-DotProduct(after,after))<=.00001f)) return false;
    }
    const auto nearPosition=[&](unsigned row,float oldFraction,float newFraction) {
        return std::fabs((double(w.raw[row])-raw[row])+(double(oldFraction)-newFraction))<=.0005;
    };
    return nearPosition(12,w.fraction.x,fraction.x) && nearPosition(13,w.fraction.y,fraction.y)
        && nearPosition(14,w.fraction.z,fraction.z);
}
static bool StowedOnBack(const ReloadAmmoPresentation& ammo) {
    return ammo.active && !ammo.held && (ammo.specialBack || (ammo.launcherBack && !ammo.magazinePouch));
}
static bool StowedOnChest(const World& w) {
    return w.shell.active && !w.shell.held && !StowedOnBack(w.shell) && w.source.chestLate;
}
static void PresentWorld(uint8_t* resource,const uint64_t* handle,unsigned slot) {
    if(!resource || !handle || IsBadReadPtr(resource,0x5C)||IsBadReadPtr(handle,8)) return;
    const auto raw=Affine(Read(resource+0x10));const auto fraction=Read3((float*)(resource+0x50));
    Lock();const World* match=nullptr;bool owned=false,ambiguous=false;
    bool hideBodyPart=false;
    if(proneNext && !controls::VehicleMode() && !controls::LoadingControls()){
        const auto now=GetTickCount();
        for(unsigned i=0;i<128;++i){
            const auto& p=proneParts[(proneNext+127-i)%128];
            if(!p.handle||now-p.tick>200)break;
            if(p.handle!=*handle||p.owner!=uintptr_t(g_playerGfx)||memcmp(&fraction,&p.fraction,sizeof fraction)
                || !Near(raw,p.raw))continue;
            // Refill from native on the first draw leaving prone.
            owned=true;hideBodyPart=fc2vr::prone::Active();
            if(!hideBodyPart)break;
            static unsigned seen=0;
            if(!(seen&(1u<<p.bone))){seen|=1u<<p.bone;DLOG("prone attachment masked bone=%d",p.bone);}
            break;
        }
    }
    const World* rounded=nullptr;
    const World* firingPart=nullptr;
    bool roundedAmbiguous=false, newestPublication=true,displayChild=false,compatibleChild=false;
    bool captureOwned=false;
    const unsigned bit=MarkerBit(*handle);
    const unsigned markers=(markerMask[bit/64]&(uint64_t(1)<<(bit%64))) ? (std::min)(markerWorldNext,MarkerResources) : 0;
    for(unsigned i=0;i<Resources+markers;++i) {
        const auto& w=i<Resources ? worlds[(worldNext+Resources-1-i)%Resources]
            : markerWorlds[(markerWorldNext+MarkerResources-1-(i-Resources))%MarkerResources];
        if(!w.source.body || w.handle!=*handle) continue;
        const bool marker=i>=Resources && w.source.frame.map && render.map;
        displayChild|=marker;
        owned=true;
        if(CaptureSource(w.source))captureOwned=true;
        if(newestPublication) {
            newestPublication=false;
            // The native firing animation can displace the world part from
            // the wrist snapshot. The exact local weapon/attachment publisher
            // still knows its wrist-local mount for this handle.
            if(recoilDraw.pitch>0 && w.weaponGraphics && w.weaponGraphics==g_wGfx
                && w.source.frame.weapon==g_curWeapon && Compatible(w.source)) firingPart=&w;
        }
        if(w.wristBoundOnly) continue;
        if(w.holsterGraphics && (!render.leftHanded || !fc2vr::stowed_graphics::Contains(w.holsterGraphics)))continue;
        if(w.mortarRound && (special_reload::HeldMortarRound(w.roundGraphics)!=w.mortarRound
            || !render.source.supportSqueeze || w.source.frame.source.supportSqueeze!=render.source.supportSqueeze))continue;
        if(w.shell.launcherBack) {
            ReloadAmmoPresentation live;
            if(!manual_launcher::Presentation(w.roundGraphics,live)||live.held!=w.shell.held
                || live.visible!=w.shell.visible || live.magazinePouch!=w.shell.magazinePouch)continue;
        }
        const bool sameWorld=!memcmp(w.raw.data(),raw.data(),64)&&!memcmp(&w.fraction,&fraction,sizeof fraction);
        const bool chest=w.side==2 || StowedOnChest(w);
        if(chest?!CompatibleChest(w.source):!Compatible(w.source)) continue;
        compatibleChild|=marker;
        // A held part gets its entire pose from the wrist. Native simulation
        // and eye rendering can publish different raw transforms for that
        // same part. The publisher retires older records for this handle.
        if(w.shell.active||sameWorld) {
            if(match && (match->side!=w.side || match->shell.active!=w.shell.active || match->shell.held!=w.shell.held || match->shell.visible!=w.shell.visible
                || match->shell.magazinePouch!=w.shell.magazinePouch || match->shell.launcherBack!=w.shell.launcherBack
                || match->shell.specialBack!=w.shell.specialBack
                || match->shell.beltBox!=w.shell.beltBox
                || !Equivalent(match->source,w.source,w.shell.active?-1:w.side)
                || (w.shell.active&&(!Near(match->source.handWorld[0],w.source.handWorld[0])
                    ||!Near(match->shell.grip,w.shell.grip)||memcmp(&match->shell.pouch.center,&w.shell.pouch.center,sizeof w.shell.pouch.center))))) { ambiguous=true;break; }
            if(!match) match=&w;
        } else if(!match && !roundedAmbiguous && (!w.nested || (marker && !controls::VehicleMode() &&
                  w.side==0 && w.source.frame.mapLeftHeld==render.mapLeftHeld)) &&
                  !w.shell.active && !w.roundGraphics && SameRigidPart(w,raw,fraction)) {
            if(!rounded) rounded=&w;
            else if(rounded->side!=w.side || !Equivalent(rounded->source,w.source,w.side)) roundedAmbiguous=true;
        }
    }
    if(displayChild) {
        ++markerStats.requests;
        if(!compatibleChild)++markerStats.incompatible;
        else if(ambiguous || (!match && roundedAmbiguous))++markerStats.ambiguous;
        else if(!match && rounded)++markerStats.rounded;
        else if(!match)++markerStats.unmatched;
    }
    if(!match && !roundedAmbiguous) match=rounded;
    const bool fromWrist=(!match || ambiguous) && firingPart;
    if(fromWrist) {
        match=firingPart;
        ambiguous=false;
    }
    Matrix delta[3],worldDelta;
    const bool stowed=match && match->shell.active && !match->shell.held;
    const bool back=stowed && StowedOnBack(match->shell);
    const bool moveWithChest=match && StowedOnChest(*match);
    for(auto& d:delta)d=Identity();
    const bool correct=match && !ambiguous && ((stowed && !moveWithChest)
        || Deltas(match->source,delta,&worldDelta,moveWithChest?2:match->side));
    if(owned) {
        const auto table=*(uint8_t**)resource;
        if(table && slot<4 && !IsBadReadPtr(table+4+slot*4,4)) {
            auto provider=*(uint8_t**)(table+4+slot*4);
            if(provider && !IsBadWritePtr(provider+0x30,64)) {
                auto corrected=raw;
                if(correct) {
                    if(match->shell.active&&!match->shell.held) {
                        if(back) corrected=fc2vr::launchers::BackRoundPose(render,render.leftHanded);
                        else {
                            const auto& pouch=match->shell.pouch;
                            corrected=match->source.chest>=0 ? Multiply(fc2vr::body_gear::ShellOffset(pouch.center,render.worldScale),
                                match->source.chestWorld) : pouch.world;
                            if(moveWithChest) {
                                for(int k=0;k<3;++k) corrected[12+k]-=match->source.root[12+k];
                                corrected=Multiply(corrected,worldDelta);
                                for(int k=0;k<3;++k) corrected[12+k]+=match->source.root[12+k];
                            }
                            if(match->shell.magazinePouch && !match->shell.launcherBack)
                                corrected=fc2vr::body_gear::Upright(corrected);
                        }
                        if(match->shell.beltBox)corrected=Multiply(match->shell.grip,corrected);
                        corrected[12]-=fraction.x;corrected[13]-=fraction.y;corrected[14]-=fraction.z;
                    } else {
                        auto relative=fromWrist?Multiply(match->wristLocal,match->source.handWorld[1])
                            :match->shell.active?match->source.handWorld[0]:raw;
                        relative[12]+=match->gpsSeat.x;
                        relative[13]+=match->gpsSeat.y;
                        relative[14]+=match->gpsSeat.z;
                        if(match->holsterGraphics) {
                            relative[12]+=match->holsterShift.x;relative[13]+=match->holsterShift.y;relative[14]+=match->holsterShift.z;
                        }
                        relative[12]-=match->source.root[12];relative[13]-=match->source.root[13];relative[14]-=match->source.root[14];
                        if(match->shell.active)relative=Multiply(match->shell.grip,relative);
                        else if(!fromWrist) {relative[12]+=fraction.x;relative[13]+=fraction.y;relative[14]+=fraction.z;}
                        corrected=Multiply(relative,worldDelta);
                        corrected[12]+=match->source.root[12]-fraction.x;corrected[13]+=match->source.root[13]-fraction.y;corrected[14]+=match->source.root[14]-fraction.z;
                        if(!match->shell.active && match->roundGraphics && !match->mortarRound) {
                            const float travel=manual_launcher::StagedTravel(match->roundGraphics);
                            for(int k=0;k<3;++k)corrected[12+k]-=corrected[4+k]*travel;
                        }
                    }
                    if(match->shell.active&&(!match->shell.visible || (stowed && fc2vr::prone::Active())))for(int r=0;r<3;++r)for(int c=0;c<3;++c)corrected[r*4+c]=0;
                }
                if(hideBodyPart)for(int r=0;r<3;++r)for(int c=0;c<3;++c)corrected[r*4+c]=0;
                if(detail::Affine(corrected) && Dirty(provider)) {
                    float transpose[16];for(unsigned r=0;r<4;++r) for(unsigned c=0;c<4;++c) transpose[r*4+c]=corrected[c*4+r];
                    memcpy(provider+0x30,transpose,64);
                    if(captureOwned)MaskCaptureProvider(provider,64);
                    if(correct) {
                        InterlockedIncrement(&worldDraws);
                        if(match->side<2) InterlockedIncrement(&worldHandDraws[match->side]);
                        Record(2,provider,match->source,delta,moveWithChest?2:match->side);
                        if(match->side==1 && !match->shell.active)ReportRecoilDraw(match->source,2);
                        if(match->nested)InterlockedIncrement(&nestedDraws);
                        if(displayChild)++markerStats.corrected;
                        if(!match->source.frame.weapon && !match->source.frame.map)InterlockedIncrement(&gadgetDraws);
                        static bool mortarDrawReported=false;
                        if(match->mortarRound && !mortarDrawReported) {
                            mortarDrawReported=true;
                            LOG("mortar: held shell shares the left-wrist render update");
                        }
                    }
                }
            }
        }
    }
    Unlock();
}
static uint8_t* __fastcall Get(void* pool,void* edx,const uint64_t* handle) {
    const auto caller=(uintptr_t)__builtin_return_address(0);
    auto resource=originalGet(pool,edx,handle);
    if(!installed || !renderThread || !resource || !handle) return resource;
    if(overlayInstalled && pool==(void*)sites.overlayPool && caller==sites.overlayCaller) return PresentOverlay(resource,handle);
    if(pool!=(void*)sites.worldPool) return resource;
    if(caller!=sites.worldCaller[0] && caller!=sites.worldCaller[1] && caller!=sites.worldCaller[2] && caller!=sites.worldCaller[3]) {
        // Observe alternate render paths without writing to unknown providers.
        static thread_local unsigned probes=0;
        if(collectingEyeMapScreen && probes<4096 && !IsBadReadPtr(handle,8)) {
            static thread_local uintptr_t paths[12]{};
            static thread_local unsigned used=0;
            if(used<std::size(paths) && std::find(paths,paths+used,caller)==paths+used) {
                ++probes;
                const unsigned bit=MarkerBit(*handle);
                Lock();
                if(markerMask[bit/64]&(uint64_t(1)<<(bit%64)))
                for(const auto& w:markerWorlds)if(w.source.body && w.handle==*handle && w.source.frame.map) {
                    paths[used++]=caller;
                    LOG("map markers: alternate caller=%p side=%d",reinterpret_cast<void*>(caller),w.side);
                    break;
                }
                Unlock();
            }
        }
        return resource;
    }
    PresentWorld(resource,handle,*(unsigned*)sites.worldSlot);return resource;
}
} // namespace late

bool CrossbowBoltForEye(float world[16]) {
    using namespace late;
    if(!world || !g_csInit || !CrossbowPresentationEnabled())return false;
    Lock();
    const auto& seat=boltSeat;
    Matrix delta[3],motion;
    const bool valid=seat.graphics==reinterpret_cast<uintptr_t>(g_wGfx) && seat.source.frame.weapon==g_curWeapon
        && Deltas(seat.source,delta,&motion,1);
    if(valid) {
        auto local=seat.world;
        for(int i=0;i<3;++i)local[12+i]-=seat.source.root[12+i];
        auto placed=Multiply(local,motion);
        for(int i=0;i<3;++i)placed[12+i]+=seat.source.root[12+i];
        memcpy(world,placed.data(),64);
    }
    Unlock();
    return valid;
}

bool GetPhysicalScopeLens(PhysicalScopeLens& output,bool presentation) {
    using namespace late;
    if(!g_csInit || !PhysicalScopesReady() || freecam::BlocksGameplay())return false;
    PhysicalScopeLens result;Lock();
    const auto saved=physicalLens;const auto* profile=fc2vr::physical_scope::Find(saved.key);
    bool valid=saved.valid && profile && saved.graphics==reinterpret_cast<uintptr_t>(g_wGfx)
        && saved.source.frame.weapon==g_curWeapon && saved.key==g_typeKey && ModeAllowed(saved.source.frame);
    auto world=saved.frame;
    if(valid && presentation) {
        Matrix delta[3],worldDelta;
        valid=eye && Deltas(saved.source,delta,&worldDelta,1);
        if(valid) {
            world=saved.raw;
            for(int k=0;k<3;++k)world[12+k]-=saved.source.root[12+k];
            world[12]+=saved.fraction.x;world[13]+=saved.fraction.y;world[14]+=saved.fraction.z;
            world=Multiply(world,worldDelta);
            world[12]+=saved.source.root[12]-saved.fraction.x;
            world[13]+=saved.source.root[13]-saved.fraction.y;
            world[14]+=saved.source.root[14]-saved.fraction.z;
            world[12]+=saved.fraction.x;world[13]+=saved.fraction.y;world[14]+=saved.fraction.z;
            result.late=true;
        }
    }
    fc2vr::physical_scope::Lens lens;
    if(valid && fc2vr::physical_scope::BuildLens(*profile,world.data(),lens)) {
        result.key=saved.key;memcpy(result.frameWorld,world.data(),64);
        result.center=lens.center;result.right=lens.right;result.up=lens.up;result.forward=lens.forward;result.radius=lens.radius;
        result.context={presentation?render.source:saved.source.frame.source,saved.source.frame.weapon};
    } else valid=false;
    Unlock();
    if(!valid || !ShotCurrent(result.context.source,result.context.weapon))return false;
    output=result;return true;
}

void ClearPhysicalScopeStabilization(bool resetHistory) {
    if(resetHistory){late::stockFilter.Clear();}
    if(g_csInit){Lock();g_adsAim={};Unlock();}
    late::scopeShift={};
    late::scopeCorrection=fc2vr::presentation::Identity();late::scopeCorrected=false;
    late::scopeCorrectionWeapon=nullptr;
    for(auto& c:late::cached)c=late::DeltaCache{};late::cacheNext=0;
}
bool StabilizeAdsWeapon() {
    using namespace late;
    if(!optic_trials::Stabilization() || !g_csInit || !ready || !controls::SightsUp() || !fc2vr::physical_scope::Find(g_typeKey)
        || ReloadActive() || ClimbingActive() || controls::MotionSprintCurrent()
        || freecam::BlocksGameplay()){ClearPhysicalScopeStabilization();return false;}
    Lock();
    const Source* source=nullptr;
    for(unsigned p=0;p<History;++p) {
        const auto& s=poses[(poseNext+History-1-p)%History].source;
        if(s.frame.weapon==g_curWeapon && !s.rightWristPinned && !s.contact.valid
            && s.support.mode!=SupportMode::Charging && Compatible(s)){source=&s;break;}
    }
    Matrix target[3],correction=Identity();bool updated=false,stock=false;Vec3 shift{};
    if(source && !render.fittingHands) {
        const Vec3 origin{source->root[12],source->root[13],source->root[14]};
        const fc2vr::physical_scope::StabilizationOwner owner{reinterpret_cast<uintptr_t>(render.weapon),
            source->skeleton,source->graphics,render.source.generation,
            {render.source.handGeneration[0],render.source.handGeneration[1]},render.roomEpoch,render.twoHand};
        const bool controllers=ControllersAt(render,source->support,origin,target);
        stock=optic_trials::Gunstock() && fc2vr::virtual_gunstock::Sniper(g_typeKey) && render.twoHand && source->support.mode==SupportMode::Rifle;
        if(controllers && stock) {
            auto reference=target[1];
            for(unsigned row=0;row<3;++row){const auto v=render.game.ReferenceDirection({reference[row*4],reference[row*4+1],reference[row*4+2]});reference[row*4]=v.x;reference[row*4+1]=v.y;reference[row*4+2]=v.z;}
            const auto p=render.game.ReferencePosition({target[1][12]+origin.x,target[1][13]+origin.y,target[1][14]+origin.z});
            reference[12]=p.x;reference[13]=p.y;reference[14]=p.z;
            Matrix smoothed,inverse;
            updated=stockFilter.Update(owner,render.source.sequence,GetTickCount64()*.001,render.worldScale,reference,smoothed);
            if(updated) {
                for(unsigned row=0;row<3;++row){const auto v=render.game.Direction({smoothed[row*4],smoothed[row*4+1],smoothed[row*4+2]});smoothed[row*4]=v.x;smoothed[row*4+1]=v.y;smoothed[row*4+2]=v.z;}
                const auto point=render.game.Position({smoothed[12],smoothed[13],smoothed[14]});
                shift={point.x-origin.x-target[1][12],point.y-origin.y-target[1][13],point.z-origin.z-target[1][14]};
                auto raw=target[1];raw[12]=raw[13]=raw[14]=0;smoothed[12]=smoothed[13]=smoothed[14]=0;
                updated=Inverse(raw,inverse);if(updated)correction=Multiply(inverse,smoothed);
            }
        } else {
            stockFilter.Clear();
        }
    }
    if(updated){
        scopeCorrection=correction;scopeCorrected=true;scopeCorrectionWeapon=render.weapon;
        scopeShift=shift;
        const Vec3 pivot{target[1][12]+source->root[12],target[1][13]+source->root[13],target[1][14]+source->root[14]};
        g_adsAim={correction,render.game,render.gameplay,
            render.gameplay.Position(render.game.ReferencePosition(pivot)),render.gameplay.Direction(render.game.ReferenceDirection(shift)),stock,render.source,render.weapon,GetTickCount64(),optic_trials::CorrectionGeneration()};
    } else {g_adsAim={};scopeCorrected=false;scopeShift={};scopeCorrectionWeapon=nullptr;}
    for(auto& c:cached)c=DeltaCache{};cacheNext=0;
    static uint64_t last=0;static unsigned samples=0,applied=0;static float total=0,peak=0;
    ++samples;
    if(updated){++applied;const float degrees=fc2vr::physical_scope::RotationAngle(Identity(),correction)*57.29578f;total+=degrees;peak=std::max(peak,degrees);}
    const auto now=GetTickCount64();
    if(now-last>3000){last=now;LOG("ADS smoothing: key=%08x stock=%d applied=%u/%u meanDeg=%.3f peakDeg=%.3f shiftMm=%.2f",g_typeKey,int(stock),applied,samples,applied?total/applied:0.f,peak,1000*std::sqrt(shift.x*shift.x+shift.y*shift.y+shift.z*shift.z));samples=applied=0;total=peak=0;}
    Unlock();return updated;
}
bool BeginPhysicalScopeCapture() {
    using namespace late;
    if(scopeCapture.active || !physical_scope_native::Enabled())return false;
    if(!captureProviders)captureProviders.reset(new(std::nothrow) CaptureProvider[MaxCaptureProviders]);
    if(!captureProviders)return false;
    PhysicalScopeLens lens;if(!GetPhysicalScopeLens(lens,false))return false;
    Lock();
    const auto& source=physicalLens.source;
    uint64_t weaponHandles[64];unsigned weaponCount=0;
    const bool weaponSkinsValid=!physicalLens.skinned || WeaponSkinHandles(weaponHandles,weaponCount);
    const bool valid=physicalLens.valid && source.frame.weapon==lens.context.weapon && skinHandleCount>0 && weaponSkinsValid
        && source.graphics==reinterpret_cast<uintptr_t>(g_playerGfx)
        && source.skeleton==reinterpret_cast<uintptr_t>(g_playerSkel);
    if(valid) {
        scopeCapture={};scopeCapture.active=true;scopeCapture.weapon=lens.context.weapon;
        scopeCapture.skeleton=source.skeleton;scopeCapture.graphics=source.graphics;
        scopeCapture.source=source.frame.source;scopeCapture.skins=skinHandleCount;
        memcpy(scopeCapture.skin,skinHandles,skinHandleCount*sizeof skinHandles[0]);captureProviderCount=0;
        for(unsigned i=0;i<weaponCount;++i)scopeCapture.skin[scopeCapture.skins++]=weaponHandles[i];
    }
    Unlock();return valid;
}
void EndPhysicalScopeCapture() {
    using namespace late;
    scopeCapture.active=false;
    for(unsigned i=captureProviderCount;i>0;--i) {
        auto& lease=captureProviders[i-1];const auto& id=lease.identity;
        auto* p=reinterpret_cast<uint8_t*>(id.provider);
        if(!p||IsBadReadPtr(p,0x30+id.size)||IsBadWritePtr(p+0x30,id.size))continue;
        const fc2vr::physical_scope::ProviderIdentity current{reinterpret_cast<uintptr_t>(p),
            *(uintptr_t*)p,*(uintptr_t*)(p+0x24),p[0x28],id.size};
        if(lease.CanRestore(current,p+0x30)&&Dirty(p))lease.Restore(current,p+0x30);
    }
    captureProviderCount=0;scopeCapture={};
}

bool PresentationMapWorld(uint8_t* graphics,float world[16]) {
    using namespace late;
    if(!installed || !ready || !render.map || !graphics || !world || IsBadReadPtr(graphics+0x170,64)) return false;
    AttachmentSource owner;
    if(!MapAttachment(Entity(graphics),owner) || !Near(Affine(Read(graphics+0x170)),owner.world,0.0005f)) return false;
    Matrix delta[3],worldDelta;
    if(!Deltas(owner.source,delta,&worldDelta,owner.side,true)) return false;
    auto relative=owner.world;
    for(int k=0;k<3;++k) relative[12+k]-=owner.source.root[12+k];
    auto corrected=Multiply(relative,worldDelta);
    for(int k=0;k<3;++k) corrected[12+k]+=owner.source.root[12+k];
    if(!detail::Affine(corrected)) return false;
    memcpy(world,corrected.data(),64);return true;
}

static void StabilizeTorso(late::Source& source,const fc2vr::presentation::Matrix& chest,
                            const fc2vr::tracking::NativeViewSample& native) {
    using namespace fc2vr::tracking;
    using namespace fc2vr::presentation;
    static struct {
        Matrix chest{};
        uintptr_t skeleton=0, graphics=0, pawn=0, weapon=0;
        uint64_t room=0;
        uint32_t stance=0;
        bool valid=false;
        double lastShot=0,burstStart=0,burstLast=0;
    } neutral;
    const auto& frame=source.frame;
    if(!frame.bodyYaw.onFoot || !frame.weapon || !native.valid || !native.pawnData
        || native.weapon!=(uintptr_t)frame.weapon || native.desiredStance!=native.effectiveStance
        || !detail::Rigid(chest) || source.contact.valid) {
        neutral.valid=false;
        return;
    }
    const bool same=neutral.skeleton==source.skeleton && neutral.graphics==source.graphics
        && neutral.pawn==native.pawnData && neutral.weapon==native.weapon
        && neutral.room==frame.roomEpoch && neutral.stance==native.effectiveStance;
    if(!same) neutral.valid=false;
    const double age=native.timeMs-native.shotTimeMs;
    if(!native.shotSequence || age>=630) {
        neutral={chest,source.skeleton,source.graphics,native.pawnData,native.weapon,
                 frame.roomEpoch,native.effectiveStance,true};
        return;
    }
    if(!neutral.valid || age<0) return;
    // Isolated shots only animate the hands and held gun. Sustained fire can
    // also drive the stock chest into the eyes. Cancel that lean only after
    // the same rig has fired two distinct shots in quick succession.
    if(native.shotTimeMs>neutral.lastShot) {
        if(neutral.lastShot>0 && native.shotTimeMs-neutral.lastShot<=220) {
            if(!neutral.burstLast || native.shotTimeMs-neutral.burstLast>=630)
                neutral.burstStart=native.shotTimeMs;
            neutral.burstLast=native.shotTimeMs;
        }
        neutral.lastShot=native.shotTimeMs;
    }
    const double burstAge=native.timeMs-neutral.burstLast;
    if(!neutral.burstLast || burstAge<0 || burstAge>=630) return;

    // The stock firing pose can pitch the upper torso into the HMD after the
    // eye has already been stabilized. Restore the quiet chest in model space.
    // Keep the live pawn root, leg solver, and independent tracked arms.
    Matrix inv;
    if(!Inverse(chest,inv)) return;
    const auto shift=Subtract(Read3(neutral.chest.data()+12),Read3(chest.data()+12));
    if(DotProduct(shift,shift)>.75f*.75f) return;
    const float attack=std::clamp(float((native.timeMs-neutral.burstStart)/60),0.f,1.f);
    const float weight=attack*(1.f-std::clamp(float((burstAge-300)/330),0.f,1.f));
    const auto torso=weight>=1.f ? neutral.chest : hold_detail::Blend(chest,neutral.chest,weight);
    source.torsoCorrection=Multiply(inv,torso);
    source.quietTorso=detail::Rigid(source.torsoCorrection);
    if(g_diagLog && g_c.cameraKickTrace==1 && source.quietTorso && DotProduct(shift,shift)>.0004f) {
        static double last=0;
        if(native.timeMs-last>250) {
            last=native.timeMs;
            LOG("recoil torso: restored %.1fmm chest travel",1000.f*std::sqrt(DotProduct(shift,shift))*weight);
        }
    }
}

static void RememberPresentation(uint8_t* skel,uint8_t* gfx,Bone* bones,int n,const M4& root,const float* origin,const Frame& frame,uint64_t bodySequence,const fc2vr::presentation::SupportHold& support,const unjam_contact::Applied& contact,bool rightWristPinned,const fc2vr::tracking::Vec3 (&bendHints)[2],const fc2vr::tracking::NativeViewSample& native) {
    using namespace late;
    const bool boat=BoatFreeLeft(frame);
    if(freecam::Active() || !installed || n<=0 || n>int(MaxBones) || !frame.valid || !frame.handValid || !frame.leftValid || !frame.headValid
        || (!boat && (frame.bonePubSeat || !ModeAllowed(frame))) || (!contact.valid && ReloadBlocksShotPresentation(frame))
        || (frame.twoHand && support.mode==SupportMode::None)) return;
    Lock();auto& p=poses[poseNext++%History];p=Pose{};
    p.source.frame=frame;p.source.skeleton=(uintptr_t)skel;p.source.graphics=(uintptr_t)gfx;p.source.body=bodySequence;
    p.source.hand[0]=g_slot[20];p.source.hand[1]=g_slot[12];p.source.support=support;
    p.source.contact=contact;p.source.rightWristPinned=rightWristPinned;
    p.source.root=Read(root.m);
    p.source.frame.game.P=fc2vr::tracking::Subtract(frame.game.P,Read3(root.m[3]));
    for(unsigned k=0;k<3;++k) p.source.root[12+k]+=origin[k];
    p.count=(unsigned)n;p.workerBones=*(Bone**)(gfx+0x100);ownerBones=p.workerBones;
    int upper=g_slot[15];
    // Find the shared clavicle ancestor, then ascend the single-child spine to
    // its first branching parent. The pelvis and legs retain their foot planner.
    for(int guard=0;upper>=0 && upper<n && guard<n;++guard) {
        bool common=false;for(int j=g_slot[19],g=0;j>=0 && j<n && g<n;j=bones[j].parent,++g) if(j==upper) { common=true;break; }
        if(common) break;upper=bones[upper].parent;
    }
    for(int guard=0;upper>=0 && upper<n && guard<n;++guard) {
        const int parent=bones[upper].parent;if(parent<0 || parent>=n) break;
        int children=0;for(int b=0;b<n;++b) children+=bones[b].parent==parent;
        if(children!=1) break;upper=parent;
    }
    for(int i=0;i<n;++i) {
        p.models[i]=Affine(Read(bones[i].model));p.side[i]=-1;
        if(i==g_slot[0]) continue;
        const int mapped=g_follow[i]>=0?g_follow[i]:i;
        for(int j=mapped,g=0;j>=0 && j<n && g<n;j=bones[j].parent,++g) {
            if(j==g_slot[20]) { p.side[i]=0;break; }
            if(j==g_slot[12]) { p.side[i]=1;break; }
            if(j==g_slot[17]) { p.side[i]=4;break; }
            if(j==g_slot[18]) { p.side[i]=3;break; }
            if(j==g_slot[13]) { p.side[i]=6;break; }
            if(j==g_slot[14]) { p.side[i]=5;break; }
            if(j==g_slot[19] || j==g_slot[15]) { p.side[i]=2;break; }
            if(j==upper) { p.side[i]=2;break; }
        }
    }
    if(g_chestBone>=0 && g_chestBone<n && bones[g_chestBone].hash==fc2vr::body_gear::ChestKey) {
        p.source.chest=g_chestBone;p.source.chestLate=p.side[g_chestBone]==2;
        p.source.chestWorld=Multiply(p.models[g_chestBone],p.source.root);
        if(p.source.chestLate && !native.shotKickIsolated) StabilizeTorso(p.source,p.models[g_chestBone],native);
    }
    for(int side=0;side<2;++side) if(p.source.hand[side]>=0 && p.source.hand[side]<n)
        p.source.handWorld[side]=Multiply(p.models[p.source.hand[side]],p.source.root);
    for(int side=0;side<(boat?1:2);++side) {
        const int upperArm=g_slot[side?14:18],forearm=g_slot[side?13:17],wrist=g_slot[side?12:20];
        if(upperArm>=0&&upperArm<n&&forearm>=0&&forearm<n&&wrist>=0&&wrist<n) {
            const bool mapGlove=frame.leftHanded && frame.map && handSkin.worker==p.workerBones
                && handSkin.mapSocket[side] && Near(p.models[wrist],handSkin.wristModel[side]);
            const auto& glove=mapGlove?handSkin.gloveWrist[side]:p.models[wrist];
            p.source.arms[side]={Read3(p.models[upperArm].data()+12),Read3(p.models[forearm].data()+12),Read3(glove.data()+12),true,bendHints[side]};
        }
    }
    skinHandleCount=0;
    auto entries=*(uint8_t***)(gfx+0x120);const unsigned count=*(unsigned*)(gfx+0x124);
    if(entries && count<=64 && !IsBadReadPtr(entries,count*4)) for(unsigned i=0;i<count;++i) {
        auto entry=entries[i];if(entry && !IsBadReadPtr(entry+0xC,8)) skinHandles[skinHandleCount++]=*(uint64_t*)(entry+0xC);
    }
    Unlock();
}
RecoilDrawTrace LastRecoilDraw() {
    return {late::render.frameSequence,late::recoilDraw.pitch,late::recoilReports};
}
void PreparePresentation(bool enabled) {
    static thread_local uint32_t correctionGeneration=0;
    const auto generation=optic_trials::CorrectionGeneration();
    if(correctionGeneration!=generation){
        ClearPhysicalScopeStabilization();correctionGeneration=generation;
    }
    late::scopeShift={};
    late::eye=false;late::ready=false;late::renderThread=true;late::overlayViewNext=0;
    late::recoilDraw={};late::recoilReports=0;
    late::scopeCorrection=fc2vr::presentation::Identity();late::scopeCorrected=false;
    for(auto& c:late::cached) c=late::DeltaCache{};late::cacheNext=0;
    if(freecam::Active() || !late::installed || !enabled) return;
    Lock();late::render=g_frame;Unlock();const auto& f=late::render;
    unjam_contact::Snapshot contact;
    const bool reloadBlocksShot=ReloadBlocksShotPresentation(f);
    if(reloadBlocksShot && (f.twoHand || !unjam_contact::Read(f,contact))) return;
    // SteadyCamera=0 deliberately keeps a native-camera anchor (root=false).
    // It must not turn off current-frame gun/arm presentation. Every draw still
    // proves the independent local rig, source freshness and native provenance
    // in PresentationOwnerMatches/Compatible before applying any correction.
    const bool boat=BoatFreeLeft(f);
    const bool keepMapHands=(f.mapRightHeld || f.mapLeftHeld) && MapHandHoldIsCurrent(f);
    const bool leftReady=(f.leftValid && f.leftAuthority) || (keepMapHands && f.mapLeftHeld);
    const bool rightReady=(f.handValid && f.handAuthority) || (keepMapHands && f.mapRightHeld);
    late::ready=f.valid && leftReady && f.headValid && f.headAuthority && f.bonePubValid
        && (boat || (!f.bonePubSeat && late::ModeAllowed(f) && rightReady));
    if(late::ready && !boat && !reloadBlocksShot)late::recoilDraw=SampleDrawRecoil(f);
    static ULONGLONG last=0;const auto now=GetTickCount64();
    if(now-last>5000) { last=now;LOG("interaction-21 late presentation: ready=%d twoHand=%d map=%d phone=%d worker=%ld/%ld skin=%ld supported=%ld mapSkin=%ld phoneSkin=%ld gadgetDraws=%ld worldSources=%ld/%ld worldDraws=%ld left=%ld right=%ld overlaySources=%ld/%ld overlayLeft=%ld overlayRight=%ld markerSources=%ld markerDraws=%ld screenDepth=%ld boatLeft=%ld",late::ready,f.twoHand,f.map,f.phone,
        late::workerMatched,late::workerSeen,late::skinDraws,late::supportedDraws,late::mapDraws,late::phoneDraws,late::gadgetDraws,late::worldMatched,late::worldSeen,late::worldDraws,late::worldHandDraws[0],late::worldHandDraws[1],late::overlayMatched,late::overlaySeen,late::overlayDraws[0],late::overlayDraws[1],late::nestedMatched,late::nestedDraws,late::overlayDepthDraws,late::boatLeftDraws);
        if(f.map) {
            const auto& miss=late::overlayMisses;
            LOG("GPS tiles: cumulative source=%u context=%u ambiguous=%u transform=%u capacity=%u",
                miss.source,miss.context,miss.ambiguous,miss.transform,miss.capacity);
        }
    }
}
void BeginPresentationEye() {
    late::eye=late::ready;
    late::collectingEyeMapScreen=controls::MapPresentation() && !controls::VehicleMode()
        && !controls::MonocularOut() && !controls::PhoneOut();
    if(late::collectingEyeMapScreen || GpsPursuitEnabled())
        for(auto& screen:late::eyeMapScreens) screen={};
}
void EndPresentationEye() {
    if(late::collectingEyeMapScreen) {
        static DWORD next=0;
        const DWORD now=GetTickCount();
        if(!next || LONG(now-next)>=0) {
            const auto& m=late::markerStats;
            LOG("map markers: mode=%d requests=%u corrected=%u rounded=%u unmatched=%u ambiguous=%u incompatible=%u",
                PaperMapType(),m.requests,m.corrected,m.rounded,m.unmatched,m.ambiguous,m.incompatible);
            late::markerStats={};next=now+2000;
        }
    } else late::markerStats={};
    late::eye=false;
    late::collectingEyeMapScreen=false;
}
static void InstallPresentation(PatchFn patch) {
    if(!gameaddr::Verified() || !g_c.weaponInHand) return;
    const uint8_t pro6[]={0x55,0x8B,0xEC,0x83,0xE4,0xF0};
    const uint8_t cache7[]={0x51,0x53,0x55,0x8B,0x6C,0x24,0x10};
    const uint8_t get7[]={0x8B,0x41,0x0C,0x8B,0x4C,0x24,0x04};
    // Preflight every seam before the first patch. Partial install stays inert.
    if(!gameaddr::LocalMatch(g_base,0x10611660 - 0x10000000,pro6,6)||!gameaddr::LocalMatch(g_base,0x103DFA70 - 0x10000000,pro6,6)
        ||!gameaddr::LocalMatch(g_base,0x1050D300 - 0x10000000,pro6,6)||!gameaddr::LocalMatch(g_base,0x103A5A90 - 0x10000000,cache7,7)
        ||!gameaddr::LocalMatch(g_base,0x1043B920 - 0x10000000,get7,7)) { LOG("onfoot-15 late presentation: unsupported native entry");return; }
    if(!late::ResolveSites()) { LOG("pala-124 late presentation: native address preflight failed");return; }
    late::writeGet=(late::Get_t)late::VA(0x1043B7E0);
    const bool get=patch(late::VA(0x1043B920),get7,7,(void*)&late::Get,(void**)&late::originalGet);
    const bool worker=patch(late::VA(0x10611660),pro6,6,(void*)&late::Worker,(void**)&late::originalWorker);
    const bool fill=patch(late::VA(0x103DFA70),pro6,6,(void*)&late::Fill,(void**)&late::originalFill);
    const bool cache=patch(late::VA(0x103A5A90),cache7,7,(void*)&late::Cache,(void**)&late::originalCache);
    const bool publish=patch(late::VA(0x1050D300),pro6,6,(void*)&late::Publish,(void**)&late::originalPublish);
    late::installed=get && worker && fill && cache && publish;
    LOG("onfoot-15 late presentation hooks: get=%d worker=%d fill=%d cache=%d publish=%d enabled=%d",get,worker,fill,cache,publish,late::installed);
    const uint8_t compass5[]={0x51,0x53,0x55,0x56,0x57};
    const uint8_t displayGet5[]={0xE8,0xB6,0x80,0x09,0x00};
    if(late::installed && gameaddr::LocalMatch(g_base,0x1008A520 - 0x10000000,compass5,5)
        && gameaddr::LocalMatch(g_base,0x103A3865 - 0x10000000,displayGet5,5))
        late::overlayInstalled=patch(late::VA(0x1008A520),compass5,5,(void*)&late::CompassUpdate,(void**)&late::originalCompassUpdate);
    LOG("overlay-18 compass display hook: enabled=%d",late::overlayInstalled);
    const uint8_t nearCommand[]={0x8b,0x41,0x6c,0x8d,0x14,0xc5,0,0,0,0,0x2b,0xd0,
        0x8b,0x41,0x68,0x8b,0x4c,0x24,0x04,0x89,0x4c,0xd0,0xe0,0xc2,0x04,0};
    const uint8_t specialView[]={0x74,0x0e,0x8b,0x4d,0x28,0x83,0x79,0x04,0,
        0xc6,0x44,0x24,0x0f,1,0x75,0x05,0xc6,0x44,0x24,0x0f,0};
    const uint8_t nearPass[]={0x80,0x7d,0x34,0,0x89,0x4c,0x24,0x1c,0x74,0x07,0x83,0xc9,4,
        0x89,0x4c,0x24,0x1c,0x80,0x7c,0x24,0x0f,0,0x75,0x22};
    late::overlayDepthVerified=late::overlayInstalled
        && gameaddr::LocalMatch(g_base,0x1044DFC0 - 0x10000000,nearCommand,sizeof nearCommand)
        && gameaddr::LocalMatch(g_base,0x103A205E - 0x10000000,specialView,sizeof specialView)
        && gameaddr::LocalMatch(g_base,0x103A2C77 - 0x10000000,nearPass,sizeof nearPass);
    LOG("interaction-21 screen world-depth route: verified=%d",late::overlayDepthVerified);
}
