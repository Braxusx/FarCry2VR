// Physical jam progress runs only on the local native interaction owner.
// The native completion routine owns the counter, condition and cleared events.
namespace physical_unjam {
using fc2vr::unjam::Sample;
static volatile LONG supported=0,active=0;
static volatile ULONGLONG activeTime=0;
static void* volatile activeWeapon=nullptr;
using Complete=void (__fastcall*)(void*,void*);
static Complete original=nullptr;
struct Owner {uint8_t *weapon=nullptr,*controller=nullptr,*gfx=nullptr,*sk=nullptr,*entity=nullptr,*pawn=nullptr;Bone* bones=nullptr;int count=0;uint32_t key=0;};
static bool Readable(const void* p,size_t n){return p&&!IsBadReadPtr(p,n);}
static bool Graph(const Owner& o) {
    if(!o.pawn||o.pawn!=g_pawn||o.weapon!=g_curWeapon||o.gfx!=g_wGfx||o.sk!=g_wSkel
        ||!Readable(o.weapon,0x28)||*(uint8_t**)(o.weapon+0x24)!=o.controller||!Readable(o.controller,0x30)
        ||*(uint8_t**)o.controller!=o.weapon||!Readable(*(uint8_t**)(o.controller+4),0xC0)||!Readable(o.gfx,0x1B0)||o.sk!=o.gfx+0xE0
        ||*(Bone**)(o.sk+0x20)!=o.bones||*(int*)(o.sk+0x2C)!=o.count||!Readable(o.bones,o.count*sizeof(Bone)))return false;
    auto wh=*(uint8_t**)(o.weapon+8),gh=*(uint8_t**)(o.gfx+8);
    return Readable(wh,16)&&Readable(gh,16)&&*(uint8_t**)(wh+12)==o.entity&&*(uint8_t**)(gh+12)==o.entity;
}
static bool Inspect(Owner& o) {
    o={};if(!supported||!g_c.physicalUnjam||!g_jamSupported||!WeaponAttachmentAllowed()||controls::PassiveRide()||g_climbWas)return false;
    o.weapon=(uint8_t*)g_curWeapon;o.controller=nullptr;o.gfx=g_wGfx;o.sk=g_wSkel;o.pawn=g_pawn;
    if(!Readable(o.weapon,0x28)||!Readable(o.sk,0x30))return false;
    o.controller=*(uint8_t**)(o.weapon+0x24);o.bones=*(Bone**)(o.sk+0x20);o.count=*(int*)(o.sk+0x2C);
    if(o.count<1||o.count>32||!Readable(o.bones,o.count*sizeof(Bone)))return false;
    o.key=fc2vr::weapons::IsIthacaRig(o.bones,o.count)?fc2vr::weapons::IthacaWeaponKey:PistolRigKey(o.bones,o.count);
    if(!o.key)return false;
    auto wh=*(uint8_t**)(o.weapon+8);if(!Readable(wh,16))return false;o.entity=*(uint8_t**)(wh+12);
    return o.entity&&Graph(o);
}
static bool Eligible(const Owner& o) {
    const int jam=*(int*)(o.controller+0x18);const float condition=*(float*)(o.controller+0x0C);
    return jam>0&&jam<=100&&std::isfinite(condition)&&condition>0;
}
static bool Owns(Owner& o) {
    if(!Inspect(o)||!Eligible(o))return false;
    Frame f;Lock();f=g_frame;Unlock();
    // Exact palm calibration is required for this first contact slice. Unknown
    // controller layouts retain the native unjam input and completion path.
    return f.weapon==o.weapon&&f.runtimePalm[0]&&f.runtimePalm[1];
}
static void __fastcall HookComplete(void* controller,void* edx) {
    Owner o;if(Owns(o)&&controller==o.controller)return;
    original(controller,edx);
}
static fc2vr::unjam::State gesture;
static Owner previous;
static uint64_t contactRevision=0;
static Owner finishing;
static ULONGLONG contactUntil=0;
static bool Same(const Owner&a,const Owner&b){return a.weapon==b.weapon&&a.controller==b.controller&&a.gfx==b.gfx&&a.bones==b.bones&&a.pawn==b.pawn&&a.entity==b.entity&&a.key==b.key;}
static void Reset(){gesture.Clear();previous=finishing={};contactUntil=0;contactRevision=0;active=0;activeTime=0;activeWeapon=nullptr;unjam_contact::Clear();}
static void PublishContact(const Frame& f,const Owner& o) {
    M4 root,world;memcpy(root.m,o.bones[0].model,64);memcpy(world.m,o.gfx+0x170,64);
    const auto contactWorld=Mul(root,world);fc2vr::presentation::Matrix matrix;memcpy(matrix.data(),contactWorld.m,64);
    unjam_contact::Publish(f,matrix,unjam_contact::ShapeFor(o.key));
}
static bool Tracked(const Frame& f) {
    return f.valid&&f.handValid&&f.leftValid&&f.headValid&&f.handAuthority&&f.leftAuthority&&f.headAuthority
        &&!f.handSynth&&!f.leftSynth&&xr::InputCurrent(f.source,0)&&xr::InputCurrent(f.source,1)&&xr::HeadCurrent(f.source)
        &&std::isfinite(f.worldScale)&&f.worldScale>.01f;
}
static bool FinishContact(const Frame& f) {
    if(!contactUntil||GetTickCount64()>contactUntil||f.twoHand||f.weapon!=finishing.weapon
        ||!Tracked(f)||!g_c.physicalUnjam||controls::PassiveRide()||g_climbWas||SupportContactBusy()
        ||!WeaponAttachmentAllowed()||!Graph(finishing)||*(int*)(finishing.controller+0x18)!=0)return false;
    PublishContact(f,finishing);return true;
}
static bool Progress(const Owner& o,bool tap,bool shake) {
    if((!tap&&!shake)||!Graph(o)||!Eligible(o)||!original)return false;
    const int before=*(int*)(o.controller+0x18),clip=*(int*)(o.controller+0x20);
    original(o.controller,nullptr);
    if(!Graph(o))return false;
    const int after=*(int*)(o.controller+0x18),ammo=*(int*)(o.controller+0x20);
    InterlockedIncrement(&g_jamEpoch);
    const bool advanced=after==before-1&&ammo==clip;
    LOG("unjam-159: %s owner=%p key=%08x counter=%d->%d clip=%d->%d advanced=%d",tap?"tap":"shake",o.weapon,o.key,before,after,clip,ammo,advanced);
    if(advanced){PlayUnjamCue(o.weapon,o.key,shake);xr::Haptic(0,after?.9f:1.f,after?.065f:.11f);xr::Haptic(1,after?.38f:.8f,after?.035f:.09f);}
    return advanced;
}
static void Tick(const Frame& f) {
    Owner o;const bool owner=Inspect(o)&&f.weapon==o.weapon;
    MaintainUnjamAudio(owner?o.weapon:nullptr,owner?o.key:0,GetTickCount64());
    const bool jammed=owner&&Eligible(o)&&f.runtimePalm[0]&&f.runtimePalm[1];
    // Keep the free support palm against a healthy Ithaca too. Native reload,
    // support holding, other held objects and broken guns retain their owners.
    const bool everyday=owner&&o.key==fc2vr::weapons::IthacaWeaponKey&&!f.twoHand
        &&ContactSettled()&&!ReloadActive()&&*(float*)(o.controller+0x0C)>0;
    if((!jammed&&!everyday)||controls::PhysicalThrowClaimed(0)||SupportContactBusy()){
        if(!controls::PhysicalThrowClaimed(0)&&FinishContact(f)){gesture.Clear();active=0;return;}
        Reset();return;
    }
    contactUntil=0;finishing={};
    if(!Same(o,previous)){gesture.Clear();unjam_contact::Clear();previous=o;}
    if(!Tracked(f)){gesture.Clear();unjam_contact::Clear();active=0;return;}
    active=jammed;activeWeapon=o.weapon;activeTime=GetTickCount64();
    PublishContact(f,o);
    unjam_contact::Snapshot snapshot;fc2vr::tracking::Vec3 palm;
    Sample in;in.owner=reinterpret_cast<uintptr_t>(o.weapon);in.allowed=in.jammed=in.tracked=true;
    if(!f.twoHand) {
        if(!unjam_contact::Read(f,snapshot)||!unjam_contact::LocalPalm(f,snapshot,palm)){gesture.Clear();return;}
        if(contactRevision!=snapshot.revision){gesture.Clear();contactRevision=snapshot.revision;}
        in.shape=fc2vr::unjam_pose::MetricShape(snapshot.geometry);in.palm=palm;
    }
    in.sequence=f.source.sequence;in.generation=f.source.generation;in.leftGeneration=f.source.handGeneration[0];in.rightGeneration=f.source.handGeneration[1];in.nowMs=f.source.receivedMs;
    in.grip=f.lSqueeze>.35f;in.supportHeld=f.twoHand;
    const auto left=Read3(f.lgripO),right=Read3(f.gripO),head=Read3(f.headO);
    in.handRelative=f.inputReference.LocalDirection(fc2vr::tracking::Scale(fc2vr::tracking::Subtract(left,right),1/f.worldScale));
    in.handTravel=f.inputReference.LocalDirection(fc2vr::tracking::Scale(fc2vr::tracking::Subtract(left,head),1/f.worldScale));
    in.weaponForward=f.inputReference.LocalDirection(Read3(f.aimB));
    in.weaponUp=f.inputReference.LocalDirection(Read3(f.aimU));
    in.headPosition=f.inputReference.LocalPosition(fc2vr::tracking::Scale(head,1/f.worldScale));
    const auto result=gesture.Step(in);
    if(!jammed&&result.tap){PlayUnjamCue(o.weapon,o.key,false);xr::Haptic(0,.65f,.045f);xr::Haptic(1,.25f,.025f);}
    if(jammed&&Progress(o,result.tap,result.shake)&&*(int*)(o.controller+0x18)==0){
        // A one-step jam must not delete the collision in its impact frame.
        finishing=o;contactUntil=GetTickCount64()+450;gesture.Clear();active=0;ObserveJamCue();
    }
}
static void Install(uintptr_t base,bool known,PatchFn patch) {
    if(!known||!g_jamSupported)return;
    PrepareUnjamCues();
    // Complete native routine checked on both shipped images, including its
    // decrement, condition gate, presentation flag update and cleared events.
    const uintptr_t at=base+(gameaddr::Detect()==gameaddr::GOG?0x130BA0u:0x131770u);
    static const uint8_t body[]={0x0F,0x57,0xC0,0x83,0xEC,0x34,0x53,0x55,0x56,0x8B,0xF1,0x0F,0x2F,0x46,0x0C,0x57,0x0F,0x83,0x46,0x01,0,0,0x83,0xCF,0xFF,0x01,0x7E,0x18,0xE8,0x3F,0xDD,0xFF,0xFF,0x83,0x7E,0x18,0};
    uint8_t bytes[sizeof body]{};
    if(fc2vr::diagnostics::CopyReadable(at,bytes,sizeof bytes)!=sizeof bytes||memcmp(body,bytes,sizeof bytes))return;
    supported=patch(at,body,6,(void*)&HookComplete,(void**)&original);
    LOG("unjam-159: physical pistol/Ithaca native completion=%d",supported);
}
}
bool PhysicalUnjamActive(){return physical_unjam::active&&physical_unjam::activeWeapon==g_curWeapon&&GetTickCount64()-physical_unjam::activeTime<=100;}
bool PhysicalUnjamInput(){physical_unjam::Owner o;return physical_unjam::Owns(o);}
static void PhysicalUnjamTick(const Frame& f){physical_unjam::Tick(f);}
