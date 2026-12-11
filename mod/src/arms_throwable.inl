// Presentation lease on CGadgetUseThrowStrategy's own prepared projectile.
// The native Launch routine continues to own ammo, fuse, damage and Havok.
namespace native_throw {
using Prepare=Handle** (__fastcall*)(void*,void*,Handle**);
// CEntity::Attach takes the bone key by const reference, not by value.
// GOG 105463D4 / Steam 105542D4 dereferences this argument before lookup.
using Attach=void (__fastcall*)(void*,void*,uint32_t,uint32_t,const uint32_t*,int,int);
using Detach=void (__fastcall*)(void*,void*,uint32_t,uint32_t);
static Prepare prepare=nullptr;static Attach attach=nullptr;static Detach detach=nullptr;
static uintptr_t strategyType=0;
static fc2vr::presentation::NativePistolPoses poses;
static std::atomic<int> posedHand{-1};
static std::atomic<uint8_t*> ownedGraphics{nullptr};
static uint8_t* refusedGadget=nullptr;static uint64_t refusedGeneration=0;
struct Lease {
    Handle* object=nullptr;Handle* parent=nullptr;
    uint8_t* player=nullptr;uint8_t* gadget=nullptr;uint8_t* strategy=nullptr;uint8_t* graphics=nullptr;
    uint32_t parentBone=0;bool hadParent=false,visible=false;
    M4 original{},offset{};int hand=-1,bone=-1,kind=0;
    uint64_t generation=0;fc2vr::authority::Stamp source{};
    bool pending=false;DWORD releaseTime=0;
};
static Lease lease;
static bool Entity(Handle* h) {return h && !IsBadReadPtr(h,sizeof *h) && h->ent && !IsBadReadPtr(h->ent,0xA4);}
static M4 Read(const void* p) {M4 m;memcpy(m.m,p,64);m.m[0][3]=m.m[1][3]=m.m[2][3]=0;m.m[3][3]=1;return m;}
static bool Rigid(const M4& m) {fc2vr::presentation::Matrix a;memcpy(a.data(),m.m,64);return fc2vr::presentation::detail::Rigid(a);}
static bool Rig(Bone*& bones,int& n) {
    auto sk=(uint8_t*)g_playerSkel;
    if(!sk || IsBadReadPtr(sk+0x20,16))return false;
    bones=*(Bone**)(sk+0x20);n=*(int*)(sk+0x2C);
    return bones && n>0 && n<=512 && !IsBadReadPtr(bones,n*sizeof(Bone));
}
static bool BoneWorld(int bone,M4& out) {
    Bone* bones=nullptr;int n=0;
    if(!Rig(bones,n) || bone<0 || bone>=n || !g_playerEntR || IsBadReadPtr(g_playerEntR+0x30,64))return false;
    out=Mul(Read(bones[bone].model),Read(g_playerEntR+0x30));return Rigid(out);
}
static void World(uint8_t* ent,const M4& m) {
    using Set=void (__fastcall*)(void*,void*,const float*,void*);
    // 104DF440 is attachment-relative and would overwrite +80 then multiply
    // by the bone again. 104DF850 publishes an absolute matrix to components.
    alignas(16) M4 aligned=m;((Set)A(0x104DF850))(ent,nullptr,&aligned.m[0][0],nullptr);
}
static void RestoreLaunchSize(uint8_t* strategy) {
    if(lease.strategy!=strategy || !Entity(lease.object))return;
    M4 world=Read(lease.object->ent+0x30);
    fc2vr::presentation::Matrix unit;memcpy(unit.data(),world.m,64);
    if(fc2vr::throwing::UnitLaunchPose(unit,lease.kind)) {
        memcpy(world.m,unit.data(),64);World(lease.object->ent,world);
    }
}
static void Clear(bool restore) {
    posedHand=-1;
    ownedGraphics=nullptr;
    auto old=lease;lease={};
    // Never restore a world projectile or a recycled pawn. Handles retain the
    // entity identity while borrowed; all actual attachment edits are native.
    if(restore && Entity(old.object) && old.player==g_playerEntR && !controls::LoadingControls()) {
        auto ent=old.object->ent;
        auto at=*(uint8_t**)(ent+0x78);
        auto parent=at && !IsBadReadPtr(at,0xC0)?*(Handle**)(at+0x18):nullptr;
        if(Entity(parent) && parent->ent==old.player) {
            detach(old.player,nullptr,old.object->idLo,old.object->idHi);
            if(old.hadParent && Entity(old.parent)) {
                attach(old.parent->ent,nullptr,old.object->idLo,old.object->idHi,&old.parentBone,0,0);
                at=*(uint8_t**)(ent+0x78);
                if(at && !IsBadWritePtr(at+0x80,64))memcpy(at+0x80,old.offset.m,64);
            }
            World(ent,old.original);
            ((SetVis_t)A(0x104DDB20))(ent,nullptr,old.visible?1:0);
        }
    }
    HandleRelease(old.parent);HandleRelease(old.object);
}
static bool Init() {
    if(!gameaddr::Verified())return false;
    const bool gog=gameaddr::Detect()==gameaddr::GOG;
    const uintptr_t p=g_base+(gog?0x1A86F0:0x1AABE0),a=g_base+(gog?0x4D42F0:0x4E1A80),d=g_base+(gog?0x4D2A60:0x4E01D0);
    constexpr uint8_t prep[]={0x83,0xec,0x3c,0x53,0x55,0x56,0x57,0x8b,0xf1};
    constexpr uint8_t att[]={0x8b,0x44,0x24,0x08,0x56,0x57,0x8b,0xf9,0x8b,0x4c,0x24,0x0c,0x50,0x51};
    constexpr uint8_t det[]={0x51,0x8b,0x44,0x24,0x08,0x53,0x55,0x8b,0x6c,0x24,0x14,0x56,0x57,0x55,0x8b,0xd9};
    if(memcmp((void*)p,prep,sizeof prep)||memcmp((void*)a,att,sizeof att)||memcmp((void*)d,det,sizeof det))return false;
    strategyType=g_base+(gog?0xDA0058:0xE26418);
    if(*(uintptr_t*)(strategyType+0x64)!=g_base+(gog?0x1A8320:0x1AA810))return false;
    prepare=(Prepare)p;attach=(Attach)a;detach=(Detach)d;
    std::string path=g_ini;auto slash=path.find_last_of("\\/");
    if(slash!=std::string::npos) {
        path.resize(slash+1);path+="fc2vr_native_throw_pose.bin";
        if(FILE* file=fopen(path.c_str(),"rb")) {
            uint8_t bytes[fc2vr::presentation::NativePistolPoses::MaxBytes+1];
            size_t n=fread(bytes,1,sizeof bytes,file);bool ok=!ferror(file);fclose(file);
            if(ok)fc2vr::presentation::ParseNativePistolPoses(bytes,n,poses);
        }
    }
    LOG("throw-153: native projectile presentation verified, authored grip records=%u",unsigned(poses.count));
    return true;
}
// The render worker sees only the published graphics identity. Its existing
// attachment validation still proves the current player, hand and transform.
static bool OwnedGraphics(uint8_t* gfx) {return gfx && ownedGraphics.load()==gfx;}
static bool Current(uint8_t* gadget,const Frame& f) {
    if(!lease.object)return false;
    return Entity(lease.object) && lease.player==g_playerEntR && lease.gadget==gadget
        && lease.generation==f.source.generation && lease.strategy && !IsBadReadPtr(lease.strategy,0xC8)
        && *(uintptr_t*)lease.strategy==strategyType && *(uint8_t**)(lease.strategy+0x38)==gadget
        && *(uint32_t*)(lease.strategy+0x88)==lease.object->idLo && *(uint32_t*)(lease.strategy+0x8C)==lease.object->idHi;
}
static void Refuse(uint8_t* gadget,const Frame& frame) {
    Clear(true);refusedGadget=gadget;refusedGeneration=frame.source.generation;
    LOG("throw-153: native attachment rejected; retry requires a context or inventory change");
}
static void Update(const Frame& f,uint8_t* gadget,int kind) {
    const int hand=controls::PhysicalThrowHand();
    float visual[7]{};int vk=0;bool held=false;
    const bool hover=controls::PhysicalThrowVisual(visual,vk,held,&f.source);
    const bool allowed=prepare && gadget && g_playerEntR && controls::NormalControls() && !controls::LoadingControls()
        && !controls::VehicleMode() && !controls::PassiveRide() && !controls::MapOpen() && !controls::PhoneOut();
    if(!allowed || !hover || gadget!=refusedGadget || f.source.generation!=refusedGeneration){refusedGadget=nullptr;refusedGeneration=0;}
    if(lease.object && (!allowed || !Current(gadget,f) || (!hover && !lease.pending)))Clear(true);
    if(!allowed || (!hover && !lease.pending))return;
    if(refusedGadget==gadget && refusedGeneration==f.source.generation)return;
    Bone* bones=nullptr;int n=0;if(!Rig(bones,n)){Clear(true);return;}
    int target=hand>=0?g_slot[hand?12:20]:-1;
    if(hand<0)for(int i=0;i<n;++i)if(bones[i].hash==fc2vr::body_gear::ChestKey)target=i; // Spine2
    if(lease.pending) {
        if(GetTickCount()-lease.releaseTime>1500 || !xr::AcceptedInputCurrent(g_pendingSource,g_pendingHand)){Clear(true);return;}
        target=lease.bone;
    }
    if(target<0 || target>=n)return;
    if(!lease.object) {
        auto props=*(uint8_t**)(gadget+0x24);
        auto st=props && !IsBadReadPtr(props,12)?*(uint8_t**)(props+8):nullptr;
        if(!st || IsBadReadPtr(st,0xE4) || *(uintptr_t*)st!=strategyType || *(uint8_t**)(st+0x38)!=gadget)return;
        Handle* object=nullptr;prepare(st,nullptr,&object);
        if(!Entity(object)){HandleRelease(object);return;}
        Lease next;next.object=object;next.player=g_playerEntR;next.gadget=gadget;next.strategy=st;
        next.generation=f.source.generation;next.kind=kind;next.original=Read(object->ent+0x30);
        if(!Rigid(next.original)){HandleRelease(object);return;}
        next.visible=(*(uint32_t*)(object->ent+0x70)&0x100)!=0;
        auto at=*(uint8_t**)(object->ent+0x78);
        if(at && !IsBadReadPtr(at,0xC0)) {
            auto parent=*(Handle**)(at+0x18);const int index=*(int*)(at+0x1C);
            // Prepared native throwables are normally detached. Do not steal an
            // object attached to another owner or guess another rig's bone ID.
            if(Entity(parent) && parent->ent!=g_playerEntR){HandleRelease(object);return;}
            if(Entity(parent)) {
                if(index<0 || index>=n){HandleRelease(object);return;}
                next.parent=parent;++parent->ref;next.hadParent=true;next.parentBone=bones[index].hash;next.offset=Read(at+0x80);
            }
        }
        next.graphics=(uint8_t*)GetComp(object->ent,0x10FDF1AC);
        if(!next.graphics){HandleRelease(next.parent);HandleRelease(object);return;}
        lease=next;LOG("throw-150: native model lease kind=%d entity=%p",kind,object->ent);
    }
    auto ent=lease.object->ent;
    if(!lease.pending && (lease.bone!=target || lease.hand!=hand)) {
        auto previous=*(uint8_t**)(ent+0x78);
        auto parent=previous && !IsBadReadPtr(previous,0xC0)?*(Handle**)(previous+0x18):nullptr;
        if(Entity(parent)) {
            if(parent->ent!=g_playerEntR){Refuse(gadget,f);return;}
            // Native Attach ignores an existing child in the parent's list;
            // release the old bone before moving chest -> hand or restoring it.
            detach(g_playerEntR,nullptr,lease.object->idLo,lease.object->idHi);
        }
        attach(g_playerEntR,nullptr,lease.object->idLo,lease.object->idHi,&bones[target].hash,0,0);
        auto at=*(uint8_t**)(ent+0x78);
        if(!at || IsBadReadPtr(at,0xC0)){Refuse(gadget,f);return;}
        parent=*(Handle**)(at+0x18);
        if(!Entity(parent) || parent->ent!=g_playerEntR || *(int*)(at+0x1C)!=target){Refuse(gadget,f);return;}
        lease.bone=target;
        lease.hand=hand;
    }
    if(!lease.pending) {
        auto at=*(uint8_t**)(ent+0x78);
        auto parent=at && !IsBadReadPtr(at,0xC0)?*(Handle**)(at+0x18):nullptr;
        if(!Entity(parent) || parent->ent!=g_playerEntR || *(int*)(at+0x1C)!=target){Refuse(gadget,f);return;}
        M4 bone;
        if(!BoneWorld(target,bone)) {Clear(true);return;}
        M4 offset;
        const auto grip=fc2vr::throwing::HeldOffset(kind,hand);
        memcpy(offset.m,grip.data(),64);
        if(hand<0) {
            auto center=fc2vr::throwing::PouchCenter;
            if(f.leftHanded) center.right=-center.right;
            auto placed=fc2vr::body_gear::Upright(fc2vr::body_gear::ShellOffset(center,f.worldScale));
            const float scale=fc2vr::throwing::DisplayScale(kind);
            for(int r=0;r<3;++r) for(int c=0;c<3;++c) placed[r*4+c]*=scale;
            if(kind==2) for(int c=0;c<3;++c) placed[12+c]-=.15f*placed[8+c];
            memcpy(offset.m,placed.data(),64);
        }
        // The stowed offset belongs to Spine2. Native attachment updates carry
        // the object with the animated chest between inventory ticks.
        if(memcmp(at+0x80,offset.m,64)!=0) {
            memcpy(at+0x80,offset.m,64);
            World(ent,Mul(offset,bone));
        }
    }
    ((SetVis_t)A(0x104DDB20))(ent,nullptr,1);
    WorldBodyOcclusion(lease.graphics,lease.graphics+0xE0,"physical throwable");
    lease.source=f.source;ownedGraphics=lease.graphics;posedHand=lease.pending?-1:hand;
}
} // namespace native_throw

static void ApplyThrowableFingers(Bone* bones,int n,M4* world,const Frame& frame) {
    const bool magazine=ManualPistolGrasp()||ManualShotgunLeftBusy();
    const int hand=magazine?0:native_throw::posedHand.load();
    if(hand<0 || (!magazine && hand!=controls::PhysicalThrowHand()) || !xr::InputCurrent(frame.source,hand))return;
    const auto* pose=native_throw::poses.Find(magazine?1u:uint32_t(controls::PhysicalThrowKind()));
    PistolGripPose live;
    if(!pose || !CapturePistolGrip(bones,n,g_slot[20],g_slot[12],live) || !fc2vr::presentation::NativePistolFits(*pose,live.local))return;
    static const uint32_t right[15]={0x14869815,0x8d8fc9af,0xfa88f939,0x3e8f89d2,0xa786d868,0xd081e8fe,
        0x7001c5d2,0xe9089468,0x9e0fa4fe,0x50687415,0xc96125af,0xbe661539,0x4d53367d,0xd45a67c7,0xa35d5751};
    for(int f=0;f<15;++f) {
        int index=live.left[f];if(hand)for(int b=0;b<n;++b)if(bones[b].hash==right[f]){index=b;break;}
        auto local=hand?fc2vr::presentation::MirrorFinger(pose->fingers[f]):pose->fingers[f];
        M4 relative;memcpy(relative.m,local.data(),64);world[index]=Mul(relative,world[g_slot[hand?12:20]]);
    }
}
