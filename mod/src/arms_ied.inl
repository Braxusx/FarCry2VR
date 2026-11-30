// The equipped native strategy owns the prepared charge, release, inventory and remote.
// A tracked trigger can also plant that charge on a solid surface within reach.
namespace ied {
using RayCast = void (__fastcall*)(void*,void*,const float*,const float*,void*,void*,void*,int);
using Copy = float* (__fastcall*)(float*,void*,const float*);
using Forward = float* (__fastcall*)(const float*,void*,float*);
static RayCast nativeRay;
static Copy nativeCopy;
static Forward nativeForward;
using Use=void (__fastcall*)(uint8_t*,void*,void*);
using Advance=void (__fastcall*)(uint8_t*,void*);
static Use nativeUse=nullptr;
static Advance releaseCharge=nullptr,switchToRemote=nullptr;
static bool installed=false;

// GOG and Steam use the same charge IDs and native release layout.
using Vec3=fc2vr::tracking::Vec3;
using fc2vr::ied_contact::Contact;
struct Plant {
    uintptr_t strategy=0;
    Contact surface{};
};
static thread_local Plant planting;
using Resolve=void (__fastcall*)(const uint64_t*,void*,Handle**);
struct Charge {
    Handle* handle=nullptr;
    explicit Charge(uint64_t id) {
        static const auto resolve=reinterpret_cast<Resolve>(gameaddr::LocalAddress(g_base,0x1009c630));
        if(id!=UINT64_MAX && resolve) resolve(&id,nullptr,&handle);
    }
    ~Charge(){HandleRelease(handle);}
    Charge(const Charge&)=delete;
    uint8_t* Entity() const {return handle?handle->ent:nullptr;}
};
static uint64_t Id(const uint8_t* at) {uint64_t value;std::memcpy(&value,at,sizeof value);return value;}
static void WorldDepth(uint64_t id) {
    Charge charge(id);
    auto ent=charge.Entity();
    if(!ent || !*reinterpret_cast<const uint32_t*>(A(0x10FDF194))) return;
    auto gfx=static_cast<uint8_t*>(GetComp(ent,0x10FDF1AC));
    if(gfx && GadgetEntity(gfx)==ent) WorldBodyOcclusion(gfx,gfx+0xE0,"IED charge");
}
static void Depth(uintptr_t owner) {
    // The equipped graphic is the remote. The held charge and released
    // charges are separate native entities and can have their own near mask.
    static uintptr_t previousOwner=0;
    static uint64_t previousLast=UINT64_MAX;
    if(!owner || !g_nearViewport) {
        previousOwner=0;previousLast=UINT64_MAX;
        return;
    }
    const auto* strategy=reinterpret_cast<const uint8_t*>(owner);
    WorldDepth(Id(strategy+0x68));
    const auto* placed=*reinterpret_cast<const uint64_t* const*>(strategy+0x54);
    const auto count=*reinterpret_cast<const uint32_t*>(strategy+0x58);
    const auto capacity=*reinterpret_cast<const uint32_t*>(strategy+0x5c);
    uint64_t last=UINT64_MAX;
    if(placed && count && count<=capacity && count<=UINT32_MAX/sizeof(*placed)
        && !IsBadReadPtr(placed,count*sizeof(*placed))) {
        last=placed[count-1];
        if(owner!=previousOwner || last!=previousLast)
            for(uint32_t i=0;i<count;++i) WorldDepth(placed[i]);
    }
    previousOwner=owner;previousLast=last;
}

static fc2vr::interaction::Ray Hand(uintptr_t strategy,Vec3* head=nullptr) {
    using namespace fc2vr::tracking;
    if (!installed || !controls::IedControls()) return {};
    Lock();
    const auto& f=g_frame;
    const bool local=strategy && strategy==g_iedStrategy && g_equippedWeapon.IedFor((uintptr_t)f.weapon)
        && f.weapon==g_curWeapon && f.valid && f.handAuthority && f.handValid;
    const auto source=f.source;
    const auto origin=f.gameplay.Position(Read3(f.gripO));
    if(head) *head=f.gameplay.Position(Read3(f.headO));
    const auto forward=Scale(f.gameplay.Direction(Read3(f.aimB)),-1.f);
    Unlock();
    return fc2vr::interaction::MakeRay(origin,forward,local && xr::InputCurrent(source,1));
}

static void __fastcall PlaceRay(void*,uintptr_t,const float*,const float*,void*,void*,void*,int) asm("fc2vr_ied_ray");
__attribute__((used)) static void __fastcall PlaceRay(void* world,uintptr_t strategy,const float* from,const float* delta,
                                                       void* hits,void* filter,void* ignore,int flags) {
    const auto hand=Hand(strategy);
    if (!hand.valid) { nativeRay(world,nullptr,from,delta,hits,filter,ignore,flags); return; }
    const auto range=Read3(delta);
    const float length=std::sqrt(fc2vr::tracking::DotProduct(range,range));
    // Start just behind the hand so touching the surface still crosses it.
    // Beyond a palm's reach the stock strategy offers its open-space toss.
    const auto start=fc2vr::tracking::Subtract(hand.origin,fc2vr::tracking::Scale(hand.direction,.08f));
    const auto reach=fc2vr::tracking::Scale(hand.direction,std::min(length,.38f));
    nativeRay(world,nullptr,&start.x,&reach.x,hits,filter,ignore,flags);
    if (g_diagLog) {
        static DWORD last;
        const DWORD now=GetTickCount();
        if (now-last>=1000) {
            last=now;
            DLOG("IED probe: hand=(%.2f %.2f %.2f) forward=(%.3f %.3f %.3f) native=(%.3f %.3f %.3f) reach=%.2f",
                hand.origin.x,hand.origin.y,hand.origin.z,hand.direction.x,hand.direction.y,hand.direction.z,
                delta[0],delta[1],delta[2],length);
        }
    }
}

static bool OwnEquipment(uint8_t* ent,void* charge) {
    return ent==charge || ent==GadgetEntity(g_wGfx) || LocalGadgetAttachment(ent,g_playerEntR);
}
static Contact FindContact(const fc2vr::interaction::Ray& hand,uint8_t* charge,const Vec3& head) {
    const auto center=Read3(reinterpret_cast<const float*>(charge+0x60));
    return fc2vr::ied_contact::Find(hand,center,[charge](Vec3 start,Vec3 direction,float length) {
        Contact contact;
        uint32_t key=0;
        if(!GroundRayEx(&start.x,&direction.x,length,&contact.point.x,&contact.normal.x,&key,
            0x5BF,g_playerEntR,OwnEquipment,charge)) return contact;
        Handle* h=HitEntity(key);
        auto ent=h?h->ent:nullptr;
        contact.hit=true;
        if(ent) contact.target=Id(ent+8);
        HandleRelease(h);
        return contact;
    },&head);
}
static float* __fastcall ReleaseMatrix(float*,uintptr_t,const float*) asm("fc2vr_ied_matrix");
__attribute__((used)) static float* __fastcall ReleaseMatrix(float* dst,uintptr_t strategy,const float* src) {
    float* result=nativeCopy(dst,nullptr,src);
    const auto hand=Hand(strategy);
    // With an entity parent the stock release also reads this same contact
    // position before computing the child attachment.
    if(planting.strategy && planting.strategy==strategy) {
        const auto& contact=planting.surface;
        fc2vr::ied_contact::SurfacePose(dst,contact.point,contact.normal);
    } else if (hand.valid) {
        dst[12]=hand.origin.x; dst[13]=hand.origin.y; dst[14]=hand.origin.z;
        DLOG("IED release: hand origin=(%.2f %.2f %.2f)",dst[12],dst[13],dst[14]);
    }
    return result;
}

static float* __fastcall TossForward(const float*,uintptr_t,float*) asm("fc2vr_ied_forward");
__attribute__((used)) static float* __fastcall TossForward(const float* angles,uintptr_t strategy,float* dst) {
    float* result=nativeForward(angles,nullptr,dst);
    // A world-only contact has no parent ID. The stock release takes its
    // free-body branch until FixToWorld applies its attached state on return.
    if(planting.strategy && planting.strategy==strategy) {
        dst[0]=dst[1]=dst[2]=0;
        return result;
    }
    const auto hand=Hand(strategy);
    if (hand.valid) {
        dst[0]=hand.direction.x; dst[1]=hand.direction.y; dst[2]=hand.direction.z;
        DLOG("IED toss: hand forward=(%.3f %.3f %.3f)",dst[0],dst[1],dst[2]);
    }
    return result;
}

// Terrain can supply a collision point without an entity to parent to. Use
// the same physics and projectile switches that the stock attached branch
// applies. The native release still owns its regular placed list and remote.
using Component=void* (__fastcall*)(void*,void*);
using Toggle=void (__fastcall*)(void*,void*,int);
static Component physics=nullptr,projectile=nullptr;
static Toggle fixedProjectile=nullptr,attachedProjectile=nullptr;
static void FixToWorld(uint8_t* charge,void* phys,const Contact& contact) {
    if(auto component=projectile(charge,nullptr)) {
        fixedProjectile(component,nullptr,1);
        attachedProjectile(component,nullptr,1);
    }
    auto table=*static_cast<void***>(phys);
    reinterpret_cast<Toggle>(table[0xb4/4])(phys,nullptr,0);
    alignas(16) M4 world;
    std::memcpy(world.m,charge+0x30,sizeof world.m);
    if(fc2vr::ied_contact::SurfacePose(&world.m[0][0],contact.point,contact.normal)) SetEntTM(charge,world);
}
static void __fastcall UseTracked(uint8_t* strategy,void* edx,void* event) {
    Vec3 head{};
    const auto hand=Hand(reinterpret_cast<uintptr_t>(strategy),&head);
    if(!hand.valid || *reinterpret_cast<const int*>(strategy+0x60)!=0) {
        nativeUse(strategy,edx,event);return;
    }
    Charge charge(Id(strategy+0x68));
    if(!charge.Entity()) {nativeUse(strategy,edx,event);return;}
    auto contact=FindContact(hand,charge.Entity(),head);
    const auto nativeId=Id(strategy+0x90);
    if(!contact.hit && nativeId!=UINT64_MAX) {
        auto point=Read3(reinterpret_cast<const float*>(strategy+0x98));
        auto delta=fc2vr::tracking::Subtract(point,hand.origin);
        if(fc2vr::tracking::DotProduct(delta,delta)<=.34f*.34f)
            contact={nativeId,point,Read3(reinterpret_cast<const float*>(strategy+0xa4)),true};
    }
    const bool terrain=contact.hit && contact.target==UINT64_MAX;
    if(!contact.hit || (terrain && !physics(charge.Entity(),nullptr))) {nativeUse(strategy,edx,event);return;}
    std::memcpy(strategy+0x90,&contact.target,8);
    Put3(reinterpret_cast<float*>(strategy+0x98),contact.point);
    Put3(reinterpret_cast<float*>(strategy+0xa4),contact.normal);
    const auto before=*reinterpret_cast<const unsigned*>(strategy+0x58);
    const auto previous=planting;
    planting={reinterpret_cast<uintptr_t>(strategy),contact};
    releaseCharge(strategy,nullptr);
    planting=previous;
    const auto after=*reinterpret_cast<const unsigned*>(strategy+0x58);
    if(after==before+1) {
        if(terrain && charge.Entity()) {
            if(auto phys=physics(charge.Entity(),nullptr)) FixToWorld(charge.Entity(),phys,contact);
        }
        switchToRemote(strategy,nullptr);
    }
    DLOG("IED plant: charge=%p parent=%016llx point=(%.3f %.3f %.3f) normal=(%.3f %.3f %.3f) count=%u->%u",
        charge.Entity(),static_cast<unsigned long long>(contact.target),contact.point.x,contact.point.y,contact.point.z,
        contact.normal.x,contact.normal.y,contact.normal.z,before,after);
}

// Stock x86 thiscall leaves EDX free. Supply the enclosing strategy as the
// second fastcall argument while preserving ECX, the stack and return value.
__attribute__((naked,noinline)) static void RayEntry() { __asm__("movl %ebx, %edx\n\tjmp fc2vr_ied_ray"); }
__attribute__((naked,noinline)) static void MatrixEntry() { __asm__("movl %ebx, %edx\n\tjmp fc2vr_ied_matrix"); }
__attribute__((naked,noinline)) static void ForwardEntry() { __asm__("movl %esi, %edx\n\tjmp fc2vr_ied_forward"); }

static bool Install() {
    const auto address=[](uint32_t va) { return gameaddr::LocalAddress(g_base,va); };
    nativeRay=reinterpret_cast<RayCast>(address(0x104801a0));
    nativeCopy=reinterpret_cast<Copy>(address(0x10050180));
    nativeForward=reinterpret_cast<Forward>(address(0x10050700));
    auto** table=reinterpret_cast<void**>(address(0x10d9f810));
    nativeUse=reinterpret_cast<Use>(address(0x101942a0));
    releaseCharge=reinterpret_cast<Advance>(address(0x10194c70));
    switchToRemote=reinterpret_cast<Advance>(address(0x101932a0));
    physics=reinterpret_cast<Component>(address(0x10055210));
    projectile=reinterpret_cast<Component>(address(0x101926d0));
    fixedProjectile=reinterpret_cast<Toggle>(address(0x1056f500));
    attachedProjectile=reinterpret_cast<Toggle>(address(0x1056f560));
    if(!address(0x1009c630) || !physics || !projectile || !fixedProjectile || !attachedProjectile) return false;
    if(!table || !nativeUse || !releaseCharge || !switchToRemote || table[0x28/4]!=reinterpret_cast<void*>(nativeUse)) return false;
    installed=RedirectKnownCall(address(0x10193f0d),(uintptr_t)nativeRay,(void*)&RayEntry,"IED placement ray")
        && RedirectKnownCall(address(0x10192c16),(uintptr_t)nativeCopy,(void*)&MatrixEntry,"IED release matrix")
        && RedirectKnownCall(address(0x10195030),(uintptr_t)nativeForward,(void*)&ForwardEntry,"IED toss direction");
    if(installed) {
        DWORD protection;
        auto** use=table+0x28/4;
        if(!VirtualProtect(use,sizeof *use,PAGE_READWRITE,&protection)) return installed=false;
        *use=reinterpret_cast<void*>(&UseTracked);
        DWORD previous;VirtualProtect(use,sizeof *use,protection,&previous);
    }
    return installed;
}
}
