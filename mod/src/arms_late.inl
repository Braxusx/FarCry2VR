// Verified GOG and Steam 1.03 profiles. See docs/ONFOOT_CAMERA.md for native ABI/provenance evidence.
// Included in arms.cpp after native ownership helpers. No skeleton, entity,
// physics, animation, worker-output or published-world writes are made here.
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
    Matrix root{}, handWorld[2]{},chestWorld{};
    int chest=-1;
    bool chestLate=false;
    ArmPoints arms[2]{};
    SupportHold support{};
    unjam_contact::Applied contact{};
    uintptr_t skeleton=0,graphics=0;
    uint64_t body=0;
    int hand[2]={-1,-1};
    bool rightWristPinned=false;
};
struct Pose { Source source{}; Bone* workerBones=nullptr; unsigned count=0; Matrix models[MaxBones]{}; int8_t side[MaxBones]{}; };
struct Skin { Source source{}; const Matrix* output=nullptr; unsigned count=0; Matrix raw[MaxSkin]{}; int8_t side[MaxSkin]{}; };
struct World { Source source{}; uint64_t handle=0; Matrix raw{}; Vec3 fraction{}; int side=1; bool nested=false; ReloadAmmoPresentation shell{}; uint8_t* roundGraphics=nullptr; const uint8_t* mortarRound=nullptr; };
static Pose poses[History]; static unsigned poseNext=0;
static Skin skins[Resources]; static unsigned skinNext=0;
static World worlds[Resources]; static unsigned worldNext=0;
static World markerWorlds[MarkerResources]; static unsigned markerWorldNext=0;
static uint64_t skinHandles[64]{};static unsigned skinHandleCount=0;
static Bone* volatile ownerBones=nullptr;
static bool installed=false;
static thread_local Frame render;
static thread_local bool ready=false,eye=false,renderThread=false;
struct DeltaCache { uint64_t body=0;Matrix delta[3]{},world[3]{};unsigned computed=0,valid=0; };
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
    if(controls::VehicleMode() || controls::LoadingControls()) return false;
    if(f.phone) return controls::PhoneOut() && !f.map && !f.weapon && !f.twoHand
        && (controls::NormalControls() || controls::MapControls());
    if(controls::PhoneOut()) return false;
    return f.map ? (controls::MapControls() || controls::HandPresentationControls())
        && controls::MapPresentation() && !f.twoHand : controls::HandPresentationControls();
}
static bool Equivalent(const Source& a,const Source& b,int attachmentSide=-1) {
    if(a.frame.weapon!=b.frame.weapon || a.frame.boatDriver!=b.frame.boatDriver
        || a.frame.roomEpoch!=b.frame.roomEpoch || !Near(a.root,b.root)
        || a.rightWristPinned!=b.rightWristPinned
        || a.frame.map!=b.frame.map || a.frame.phone!=b.frame.phone || a.frame.twoHand!=b.frame.twoHand || a.support.mode!=b.support.mode
        || a.support.chargingBlend!=b.support.chargingBlend || a.support.chargingTrigger!=b.support.chargingTrigger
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
    const Vec3 av[]={a.support.pivot,a.support.foregrip},bv[]={b.support.pivot,b.support.foregrip};
    for(int i=0;i<2;++i) {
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
    if(!(eye || (hudLayer && ready)) || !render.valid || !PresentationOwnerMatches(s)
        || s.frame.roomEpoch!=render.roomEpoch || s.frame.boatDriver!=render.boatDriver
        || !fc2vr::authority::Fresh(s.frame.source,render.source,GetTickCount64(),0)) return false;
    if(s.frame.boatDriver)
        return BoatFreeLeft(s.frame) && BoatFreeLeft(render) && s.frame.runtimePalm[0]==render.runtimePalm[0];
    return s.frame.weapon==render.weapon
        && s.frame.runtimePalm[0]==render.runtimePalm[0] && s.frame.runtimePalm[1]==render.runtimePalm[1]
        && s.frame.twoHand==render.twoHand && s.frame.map==render.map && s.frame.phone==render.phone && s.frame.leftValid && render.leftValid
        && s.frame.headValid && render.headValid && !s.frame.bonePubSeat
        && fc2vr::authority::Fresh(s.frame.source,render.source,GetTickCount64(),1);
}
static bool Deltas(const Source& s,Matrix out[3],Matrix* worldDelta=nullptr,int attachmentSide=1,bool hudLayer=false) {
    if(!Compatible(s,hudLayer)) return false;
    if(attachmentSide<0 || attachmentSide>2) return false;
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
    if(!ControllersAt(s.frame,s.support,{},old)||!ControllersAt(render,s.support,origin,now)) return false;
    if(s.contact.valid) {
        if(!unjam_contact::Current(s.contact.snapshot,render)
            ||!fc2vr::unjam_pose::LatePair(s.contact.snapshot.geometry,old[1],now[1],old[0],now[0],
                s.contact.palmInLeft,s.contact.correction,s.contact.push,
                s.contact.snapshot.sweepValid?&s.contact.snapshot.previousPalm:nullptr)) return false;
    }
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
        entry.valid|=bit;
    }
    if((entry.valid&required)!=required) return false;
    memcpy(out,entry.delta,sizeof entry.delta);if(worldDelta) *worldDelta=entry.world[attachmentSide];return true;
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

static void __cdecl Worker(Matrix* dst,const Bone* bones,const Matrix* bind,const int32_t* remap,unsigned count,bool skipBind) {
    originalWorker(dst,bones,bind,remap,count,skipBind);
    if(!installed || !bones || bones!=ownerBones || !count || count>MaxSkin || !dst || !remap) return;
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
    if(match && !ambiguous) {
        auto& saved=skins[skinNext++%Resources];saved.source=match->source;saved.output=dst;saved.count=count;
        memcpy(saved.raw,dst,count*64);
        for(unsigned i=0;i<count;++i) saved.side[i]=match->side[remap[i]];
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
    if(!eye || !self || !remap || IsBadReadPtr(remap,8)) return;
    const auto indices=*(uint16_t**)remap;const unsigned count=*(unsigned*)(remap+4);
    if(!indices || !count || count>48 || IsBadReadPtr(indices,count*2) || IsBadWritePtr(self+0x30,count*48)) return;
    Lock();const auto saved=FindSkin(handle);Matrix delta[7];for(auto& d:delta)d=Identity();
    if(saved && Deltas(saved->source,delta)) {
        const bool boat=saved->source.frame.boatDriver!=0;
        Packed output[48];bool valid=true,corrected=false;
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
            if(valid && side>=0) {valid=ApplyPacked(native,delta[side],output[i]);corrected=true;}
        }
        if(valid && (!boat || corrected) && Dirty(self)) {
            memcpy(self+0x30,output,count*48);InterlockedIncrement(&skinDraws);Record(1,self,saved->source,delta);
            if(boat) InterlockedIncrement(&boatLeftDraws);
            if(saved->source.frame.twoHand) InterlockedIncrement(&supportedDraws);
            if(saved->source.frame.map) InterlockedIncrement(&mapDraws);
            if(saved->source.frame.phone) InterlockedIncrement(&phoneDraws);
        }
    }
    Unlock();
}
#include "arms_overlay.inl"
static void __fastcall Publish(uint8_t* gfx,void* edx) {
    const auto hood=PublishRepairHoodParts(gfx);
    special_reload::PublishMortarPose(gfx);
    originalPublish(gfx,edx);
    CompleteRepairHoodParts(gfx,hood);
    if(!installed || !writeGet || !gfx) return;
    const bool map=controls::MapPresentation() && controls::MapControls() && !controls::PhoneOut() && !controls::VehicleMode();
    // Some calls keep normal controls and never assert PhoneOut. A directly
    // attached local hand item is still provable without guessing its model.
    const bool phone=controls::PhoneOut() && !controls::MapOpen() && !g_curWeapon;
    const bool gadget=(!g_curWeapon || native_throw::OwnedGraphics(gfx)) && !controls::VehicleMode() && !controls::LoadingControls()
        && (controls::NormalControls() || phone);
    const auto* heldMortarRound=special_reload::HeldMortarRound(gfx);
    if(!map && !gadget && !heldMortarRound && (gfx!=g_wGfx || !g_curWeapon)
        && HeldLauncherRig()==fc2vr::launchers::Rig::None)return;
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
    const bool mortarRound=direct && attachment==heldMortarRound && bone==g_slot[20];
    const bool launcherRound=!direct && LoadedLauncherRound(*(uint8_t**)(parentHandle+12),bone);
    if(!direct && !map && !launcherRound)return;
    if(launcherRound) {Lock();QueueGadgetDepth(gfx,ent);Unlock();}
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
    if(!direct && !MapChildAttachment(ent,hand,nested,launcherRound))return;
    auto parts=*(uint8_t***)(gfx+0x30);const unsigned count=*(unsigned*)(gfx+0x34);
    if(!parts || !count || count>32 || IsBadReadPtr(parts,count*4)) return;
    Lock();const Source* match=nullptr;const Source* support=nullptr;bool ambiguous=false;int side=-1;
    if(!direct) { match=&nested.source;side=nested.side; }
    for(unsigned p=0;direct && p<History;++p) {
        const auto& s=poses[(poseNext+History-1-p)%History].source;
        if(!s.body||s.graphics!=(uintptr_t)g_playerGfx||s.frame.weapon!=g_curWeapon||s.frame.map!=map||s.frame.phone!=phone)continue;
        if(weaponParts&&!support&&bone==s.hand[1]&&s.hand[0]>=0&&s.frame.leftValid)support=&s;
        if(!worldMatches||ambiguous)continue;
        const bool stowed=native_throw::OwnedGraphics(gfx) && bone==s.chest && s.chestLate;
        const int candidateSide=stowed?2:bone==s.hand[1]?1:bone==s.hand[0]?0:-1;
        if(candidateSide<0||(!map&&!gadget&&!mortarRound&&candidateSide!=1)
            ||!Near(stowed?s.chestWorld:s.handWorld[candidateSide],referenceHand,0.0005f))continue;
        if(match && (side!=candidateSide || !Equivalent(*match,s,side))) { ambiguous=true;continue; }
        if(!match) { match=&s;side=candidateSide; }
    }
    const bool ordinary=match&&!ambiguous;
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
            if(!detached&&!ordinary) {
                // A return to the gun retires the detached draw even if the
                // right-hand publication is missing on this frame.
                for(auto& prior:worlds)if(prior.handle==handle&&prior.shell.active) {
                    prior.source.frame.source={};
                    prior.shell={};
                }
                continue;
            }
            const auto resource=writeGet((void*)sites.worldPool,nullptr,&handle);
            if(!resource || IsBadReadPtr(resource+0x10,0x4C)) continue;
            const auto raw=Affine(Read(resource+0x10));const auto fraction=Read3((float*)(resource+0x50));
            auto combined=raw;combined[12]+=fraction.x;combined[13]+=fraction.y;combined[14]+=fraction.z;
            if(!detached&&!Near(combined,Multiply(Affine(Read(part+0x40)),world),0.0005f)) continue;
            // Display markers cannot evict the accepted direct attachment path.
            auto& w=(direct||launcherRound) ? worlds[worldNext++%Resources] : markerWorlds[markerWorldNext++%MarkerResources];
            w.source=detached&&!launcherRound&&!mortarRound?*support:*match;w.handle=handle;w.raw=raw;w.fraction=fraction;
            w.side=detached?0:side;w.nested=!direct;w.shell=ammo;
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
static void PresentWorld(uint8_t* resource,const uint64_t* handle,unsigned slot) {
    if(!resource || !handle || IsBadReadPtr(resource,0x5C)||IsBadReadPtr(handle,8)) return;
    const auto raw=Affine(Read(resource+0x10));const auto fraction=Read3((float*)(resource+0x50));
    Lock();const World* match=nullptr;bool owned=false,ambiguous=false;
    const World* rounded=nullptr;bool roundedAmbiguous=false;
    const unsigned bit=MarkerBit(*handle);
    const unsigned markers=(markerMask[bit/64]&(uint64_t(1)<<(bit%64))) ? (std::min)(markerWorldNext,MarkerResources) : 0;
    for(unsigned i=0;i<Resources+markers;++i) {
        const auto& w=i<Resources ? worlds[(worldNext+Resources-1-i)%Resources]
            : markerWorlds[(markerWorldNext+MarkerResources-1-(i-Resources))%MarkerResources];
        if(!w.source.body || w.handle!=*handle) continue;
        owned=true;
        if(w.mortarRound && (special_reload::HeldMortarRound(w.roundGraphics)!=w.mortarRound
            || !render.source.supportSqueeze || w.source.frame.source.supportSqueeze!=render.source.supportSqueeze))continue;
        if(w.shell.launcherBack) {
            ReloadAmmoPresentation live;
            if(!manual_launcher::Presentation(w.roundGraphics,live)||live.held!=w.shell.held
                || live.visible!=w.shell.visible || live.magazinePouch!=w.shell.magazinePouch)continue;
        }
        const bool sameWorld=!memcmp(w.raw.data(),raw.data(),64)&&!memcmp(&w.fraction,&fraction,sizeof fraction);
        if(!Compatible(w.source)) continue;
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
        } else if(!match && !roundedAmbiguous && !w.nested && !w.shell.active && !w.roundGraphics && SameRigidPart(w,raw,fraction)) {
            if(!rounded) rounded=&w;
            else if(rounded->side!=w.side || !Equivalent(rounded->source,w.source,w.side)) roundedAmbiguous=true;
        }
    }
    if(!match && !roundedAmbiguous) match=rounded;
    Matrix delta[3],worldDelta;
    const bool stowed=match && match->shell.active && !match->shell.held;
    const bool back=stowed && (match->shell.specialBack || (match->shell.launcherBack && !match->shell.magazinePouch));
    const bool moveWithChest=stowed && !back && match->source.chestLate;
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
                        if(back) corrected=fc2vr::launchers::BackRoundPose(render);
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
                        auto relative=match->shell.active?match->source.handWorld[0]:raw;
                        relative[12]-=match->source.root[12];relative[13]-=match->source.root[13];relative[14]-=match->source.root[14];
                        if(match->shell.active)relative=Multiply(match->shell.grip,relative);
                        else {relative[12]+=fraction.x;relative[13]+=fraction.y;relative[14]+=fraction.z;}
                        corrected=Multiply(relative,worldDelta);
                        corrected[12]+=match->source.root[12]-fraction.x;corrected[13]+=match->source.root[13]-fraction.y;corrected[14]+=match->source.root[14]-fraction.z;
                        if(!match->shell.active && match->roundGraphics && !match->mortarRound) {
                            const float travel=manual_launcher::StagedTravel(match->roundGraphics);
                            for(int k=0;k<3;++k)corrected[12+k]-=corrected[4+k]*travel;
                        }
                    }
                    if(match->shell.active&&!match->shell.visible)for(int r=0;r<3;++r)for(int c=0;c<3;++c)corrected[r*4+c]=0;
                }
                if(detail::Affine(corrected) && Dirty(provider)) {
                    float transpose[16];for(unsigned r=0;r<4;++r) for(unsigned c=0;c<4;++c) transpose[r*4+c]=corrected[c*4+r];
                    memcpy(provider+0x30,transpose,64);
                    if(correct) {
                        InterlockedIncrement(&worldDraws);
                        if(match->side<2) InterlockedIncrement(&worldHandDraws[match->side]);
                        Record(2,provider,match->source,delta,match->side);
                        if(match->nested)InterlockedIncrement(&nestedDraws);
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
    if(caller!=sites.worldCaller[0] && caller!=sites.worldCaller[1] && caller!=sites.worldCaller[2] && caller!=sites.worldCaller[3]) return resource;
    PresentWorld(resource,handle,*(unsigned*)sites.worldSlot);return resource;
}
} // namespace late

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

static void RememberPresentation(uint8_t* skel,uint8_t* gfx,Bone* bones,int n,const M4& root,const float* origin,const Frame& frame,uint64_t bodySequence,const fc2vr::presentation::SupportHold& support,const unjam_contact::Applied& contact,bool rightWristPinned,const fc2vr::tracking::Vec3 (&bendHints)[2]) {
    using namespace late;
    const bool boat=BoatFreeLeft(frame);
    if(!installed || n<=0 || n>int(MaxBones) || !frame.valid || !frame.handValid || !frame.leftValid || !frame.headValid
        || (!boat && (frame.bonePubSeat || !ModeAllowed(frame))) || (ReloadActive() && !contact.valid)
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
    }
    for(int side=0;side<2;++side) if(p.source.hand[side]>=0 && p.source.hand[side]<n)
        p.source.handWorld[side]=Multiply(p.models[p.source.hand[side]],p.source.root);
    for(int side=0;side<(boat?1:2);++side) {
        const int upperArm=g_slot[side?14:18],forearm=g_slot[side?13:17],wrist=g_slot[side?12:20];
        if(upperArm>=0&&upperArm<n&&forearm>=0&&forearm<n&&wrist>=0&&wrist<n)
            p.source.arms[side]={Read3(p.models[upperArm].data()+12),Read3(p.models[forearm].data()+12),Read3(p.models[wrist].data()+12),true,bendHints[side]};
    }
    skinHandleCount=0;
    auto entries=*(uint8_t***)(gfx+0x120);const unsigned count=*(unsigned*)(gfx+0x124);
    if(entries && count<=64 && !IsBadReadPtr(entries,count*4)) for(unsigned i=0;i<count;++i) {
        auto entry=entries[i];if(entry && !IsBadReadPtr(entry+0xC,8)) skinHandles[skinHandleCount++]=*(uint64_t*)(entry+0xC);
    }
    Unlock();
}
void PreparePresentation(bool enabled) {
    late::eye=false;late::ready=false;late::renderThread=true;late::overlayViewNext=0;
    for(auto& c:late::cached) c=late::DeltaCache{};late::cacheNext=0;
    if(!late::installed || !enabled) return;
    Lock();late::render=g_frame;Unlock();const auto& f=late::render;
    unjam_contact::Snapshot contact;
    if(ReloadActive() && (f.twoHand || !unjam_contact::Read(f,contact))) return;
    // SteadyCamera=0 deliberately keeps a native-camera anchor (root=false).
    // It must not turn off current-frame gun/arm presentation. Every draw still
    // proves the independent local rig, source freshness and native provenance
    // in PresentationOwnerMatches/Compatible before applying any correction.
    const bool boat=BoatFreeLeft(f);
    late::ready=f.valid && f.leftValid && f.headValid && f.leftAuthority && f.headAuthority && f.bonePubValid
        && (boat || (f.handValid && f.handAuthority && !f.bonePubSeat && late::ModeAllowed(f)));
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
void BeginPresentationEye() { late::eye=late::ready; }
void EndPresentationEye() { late::eye=false; }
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
