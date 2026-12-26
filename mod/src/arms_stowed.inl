// Native inventory remains the sole owner of weapons and attachment transforms.
// The first-person stow routine hides its attached entity; correct presentation
// only after that routine has returned it to a verified non-hand body bone.
namespace stowed {
using ToWeapon=uint8_t* (__fastcall*)(void*,void*);
using SetVisible=void (__fastcall*)(void*,void*,int);
static ToWeapon toWeapon=nullptr;
static SetVisible setVisible=nullptr;
static uintptr_t graphicType=0;
static uintptr_t weaponItemType=0;
struct Lease { uint8_t* item=nullptr;uint8_t* weapon=nullptr;uint8_t* handle=nullptr;uint8_t* attachment=nullptr; };
static Lease leases[16]{};
struct HeldWeapon {uint8_t *item=nullptr,*weapon=nullptr,*handle=nullptr,*entity=nullptr;};
static HeldWeapon held{},returning{};
static HeldWeapon proneStowed[16]{};
static std::atomic<void*> hiddenWeapon{nullptr};
static uint8_t* owner=nullptr;
#include "arms_stowed_bolt.inl"
static void Reset() {
    fc2vr::stowed_graphics::Publish({});
    owner=nullptr;bolt={};held=returning={};hiddenWeapon.store(nullptr);
    for(auto& lease:leases)lease={};
    for(auto& saved:proneStowed)saved={};
}
static bool Init() {
    if(!gameaddr::Verified()) return false;
    const int build=gameaddr::Detect();
    if(build!=gameaddr::GOG && build!=gameaddr::Steam) return false;
    const auto cast=g_base+(build==gameaddr::GOG?0x18C4A0:0x18E620);
    const auto itemCtor=g_base+(build==gameaddr::GOG?0x18C440:0x18E5C0);
    const auto itemType=g_base+(build==gameaddr::GOG?0xD9F278:0xE25658);
    const auto itemGetter=g_base+(build==gameaddr::GOG?0x18C140:0x18E2A0);
    const auto itemRtti=g_base+(build==gameaddr::GOG?0x125520:0x126210);
    const auto visible=A(0x104DDB20);
    constexpr uint8_t castHead[]={0x8b,0x01,0x8b,0x50,0x14,0x56,0xff,0xd2,0x8b,0xf0,0x85,0xf6,0x74,0x2e};
    constexpr uint8_t castTail[]={0x8b,0x06,0x8b,0x50,0x04,0x8b,0xce,0xff,0xd2,0x83,0x78,0x04,0x05,0x72,0x0f,0x8b,0x40,0x18};
    constexpr uint8_t setter[]={0x53,0x8b,0x5c,0x24,0x08,0x33,0xc0,0x8a,0xe3,0x56,0x8b,0xf1,0x57,0x33,0xff,
        0x33,0x46,0x70,0x25,0x00,0x01,0x00,0x00,0x31,0x46,0x70,0x39,0xbe,0xa0,0x00,0x00,0x00,0x76,0x26,
        0x8b,0x8e,0x9c,0x00,0x00,0x00,0x83,0x3c,0xb9,0x00,0x8d,0x04,0xb9,0x74,0x0c,0x8b,0x00,0x8b,0x10,
        0x8b,0xc8,0x8b,0x42,0x38,0x53,0xff,0xd0,0x83,0xc7,0x01,0x3b,0xbe,0xa0,0x00,0x00,0x00,0x72,0xda,
        0x5f,0x5e,0x5b,0xc2,0x04,0x00};
    if(!visible || memcmp((void*)cast,castHead,sizeof castHead) || memcmp((void*)(cast+30),castTail,sizeof castTail)
        || memcmp((void*)visible,setter,sizeof setter)) return false;
    // Native inventory iteration filters CInventoryItemWeapon BEFORE ToWeapon.
    // ToWeapon immediately calls item.vt+14: it is not a generic safe cast.
    // Admit only the exact weapon-item class constructed by this native image;
    // unknown/other inventory classes must never receive that virtual call.
    constexpr uint8_t getterHead[]={0x8b,0x41,0x14,0x56,0x8b,0x70,0x0c,0x85,0xf6,0x74,0x25};
    if(memcmp((void*)(itemCtor+0x19),"\xc7\x06",2) || *(uintptr_t*)(itemCtor+0x1B)!=itemType
        || *(uintptr_t*)(itemType+4)!=itemRtti || *(uintptr_t*)(itemType+0x14)!=itemGetter
        || memcmp((void*)itemGetter,getterHead,sizeof getterHead)) return false;
    graphicType=gameaddr::LocalAddress(g_base,0x10DE9180);
    if(!graphicType) return false;
    weaponItemType=itemType;toWeapon=(ToWeapon)cast;setVisible=(SetVisible)visible;return true;
}
static uint8_t* LocalAttachment(uint8_t* entity,uint8_t* player) {
    if(!entity || entity==player || IsBadReadPtr(entity,0xA4)) return nullptr;
    auto attachment=*(uint8_t**)(entity+0x78);
    if(!attachment || IsBadReadPtr(attachment+0x18,8)) return nullptr;
    auto handle=*(uint8_t**)(attachment+0x18);
    return handle && !IsBadReadPtr(handle+12,4) && *(uint8_t**)(handle+12)==player?attachment:nullptr;
}
static bool RestoreHeldVisibility(uint8_t* entity,uint8_t* player,int wrist,bool holding) {
    if(!holding || wrist<0 || !setVisible)return false;
    const auto attachment=LocalAttachment(entity,player);
    if(!attachment || *(const int*)(attachment+0x1C)!=wrist
        || (*(const uint32_t*)(entity+0x70)&0x100)!=0)return false;
    setVisible(entity,nullptr,1);
    return true;
}
static bool BodyAttachment(uint8_t* attachment,const Bone* bones,int count) {
    int bone=*(int*)(attachment+0x1C);
    if(bone<0 || bone>=count) return false;
    for(int depth=0;depth<count;++depth) {
        if(bone==g_slot[0] || bone==g_slot[12] || bone==g_slot[20] || bone==g_slot[15] || bone==g_slot[19]) return false;
        const int parent=bones[bone].parent;
        if(parent==-1) return true;
        if(parent<0 || parent>=count || parent==bone) return false;
        bone=parent;
    }
    return false;
}
static void Update(uint8_t* pd,uint8_t* gfx,uint8_t* skel,bool suppressDraw=false) {
    // Save construction owns visibility and can contain unfinished item handles.
    // Do not inspect or dispatch inventory objects during that transition.
    if(controls::LoadingControls()) {Reset();return;}
    if(!toWeapon || !setVisible || !weaponItemType || !pd || !gfx || !skel || IsBadReadPtr(pd+0x4F4,4) || IsBadReadPtr(skel+0x20,16)) return;
    auto player=GadgetEntity(gfx);
    if(!player) return;
    if(owner!=player) {Reset();owner=player;}
    const auto bones=*(Bone**)(skel+0x20);const int count=*(int*)(skel+0x2C);
    if(!bones || count<=0 || count>512 || IsBadReadPtr(bones,count*sizeof(Bone))) return;
    auto inner=*(uint8_t**)(pd+0x4F4);
    if(!inner || IsBadReadPtr(inner,0x24)) return;
    struct Pack { uint8_t** items;uint32_t count; };
    // Native 1012C7E0/10128AF0 load [inner+4], then [pack] and [pack+4].
    auto pack=*(Pack**)(inner+4);
    if(!pack || IsBadReadPtr(pack,sizeof(Pack)) || pack->count>64
        || (pack->count && (!pack->items || IsBadReadPtr(pack->items,pack->count*sizeof(void*))))) return;
    const bool allowed=controls::LocomotionControls() && !controls::LoadingControls()
        && !controls::VehicleMode() && (!controls::PassiveRide() || suppressDraw) && !controls::PhoneOut();
    const auto activeHandle=*(uint8_t**)(inner+0x10);
    const auto activeId=*(uint32_t*)(inner+0x14),pendingId=*(uint32_t*)(inner+0x20);
    using fc2vr::holsters::Intent;
    const auto intent=Intent(controls::WeaponHoldIntent());
    suppressDraw=suppressDraw && intent!=Intent::Held;
    const bool physicalReturn=allowed && (controls::NormalControls() || controls::WalkingBriefing()) && (intent==Intent::Away || suppressDraw);
    Lease next[16]{};unsigned used=0;
    HeldWeapon nextProne[16]{};unsigned proneCount=0;
    fc2vr::stowed_graphics::List drawn{};size_t drawnCount=0;
    void* hiddenCurrent=nullptr;
    for(unsigned i=0;i<pack->count;++i) {
        auto item=pack->items[i];
        if(!item || IsBadReadPtr(item,0x1C) || *(uintptr_t*)item!=weaponItemType) continue;
        const auto itemHandle=*(uint8_t**)(item+0x14);
        if(!itemHandle || IsBadReadPtr(itemHandle,16) || !*(uint8_t**)(itemHandle+12)) continue;
        const auto id=*(uint32_t*)(item+12);
        if((id==activeId || id==pendingId) && intent==Intent::Disabled && !suppressDraw && returning.item!=item && !proneStowed[0].item)continue;
        auto weapon=toWeapon(item,nullptr);
        if(!weapon || IsBadReadPtr(weapon,0x28)) continue;
        auto handle=*(uint8_t**)(weapon+8);
        if(!handle || IsBadReadPtr(handle,16)) continue;
        auto entity=*(uint8_t**)(handle+12);
        auto attachment=LocalAttachment(entity,player);
        if(!attachment)continue;
        const bool visible=(*(uint32_t*)(entity+0x70)&0x100)!=0;
        const int bone=*(int*)(attachment+0x1C);
        const bool onWrist=bone>=0 && bone<count && bone==g_slot[12];
        const bool equipped=weapon==g_curWeapon;
        const bool active=equipped || handle==activeHandle || id==activeId;
        const auto matches=[&](const HeldWeapon& saved){return saved.item==item && saved.weapon==weapon && saved.handle==handle && saved.entity==entity;};
        if(allowed && intent==Intent::Held && equipped && onWrist)held={item,weapon,handle,entity};
        // An automatic draw may have reached a child of the arm before the
        // inventory publishes its new active ID. Body sockets stay visible.
        const bool automaticDraw=suppressDraw && (onWrist ||
            ((active || id==pendingId) && !BodyAttachment(attachment,bones,count)));
        if(physicalReturn && (automaticDraw || (active && matches(held))
            || (matches(returning) && !BodyAttachment(attachment,bones,count)))) {
            if(equipped) hiddenCurrent=weapon;
            manual_launcher::StowRound(weapon,entity,true);
            StowBolt(weapon,entity,true);
            // Native put-away briefly moves the outgoing model onto an arm
            // bone. Hide that transition while native inventory keeps moving it.
            if(visible) {
                setVisible(entity,nullptr,0);
                if(!matches(returning))LOG("holster: hid %s weapon=%p bone=%d",automaticDraw?"automatic draw":"returning",weapon,bone);
                returning={item,weapon,handle,entity};
            }
            continue;
        }
        if((allowed && equipped && onWrist && intent!=Intent::Away) || (!active && BodyAttachment(attachment,bones,count)))
        {
            manual_launcher::StowRound(weapon,entity,false);
            StowBolt(weapon,entity,false);
        }
        if(active || id==pendingId) {
            // Follow the same item through a pending draw. Never enable an
            // object that has been dropped, swapped or attached to another pawn.
            for(const auto& saved:proneStowed) if(matches(saved)) {
                if(allowed && onWrist && equipped && (intent==Intent::Held || intent==Intent::Disabled)) {
                    if(!visible && !matches(returning))setVisible(entity,nullptr,1);
                    LOG("comfort: stowed weapon reached hand, equipped bone=%d",bone);
                } else if(allowed && proneCount<16) nextProne[proneCount++]=saved;
                break;
            }
            if(allowed && onWrist && equipped && (intent==Intent::Held || intent==Intent::Disabled) && matches(returning)) {
                if(!visible)setVisible(entity,nullptr,1);
                returning={};
            }
            continue;
        }
        if(!BodyAttachment(attachment,bones,count)) continue;
        // Respect weapons authored without a visible holstered representation.
        // Native GetParams (1012DD60) returns [[weapon+24]+4].
        auto properties=*(uint8_t**)(weapon+0x24);
        auto params=properties && !IsBadReadPtr(properties,8)?*(uint8_t**)(properties+4):nullptr;
        if(!params || IsBadReadPtr(params,0xA7) || !params[0xA6]) continue;
        bool ours=false;
        for(const auto& lease:leases) if(lease.item==item && lease.weapon==weapon && lease.handle==handle && lease.attachment==attachment) ours=true;
        if(!allowed) {if(ours && visible) setVisible(entity,nullptr,0);continue;}
        // Only inactive weapons verified on the local body reach here. Keep
        // native stow visibility while prone. Inventory and grip selection
        // remain live and the normal draw path owns pending/held weapons.
        if(fc2vr::prone::Active()) {
            if(visible) setVisible(entity,nullptr,0);
            if(proneCount<16)nextProne[proneCount++]={item,weapon,handle,entity};
            static unsigned reports=0;
            if(reports++==0) LOG("comfort: prone stowed weapon hidden, draw controls retained");
            continue;
        }
        using Comp=uint8_t* (__fastcall*)(void*,void*,const void*);
        auto graphic=((Comp)A(0x104E2CC0))(entity,nullptr,(const void*)A(0x10FDF1AC));
        if(!graphic || IsBadReadPtr(graphic,0x134) || *(uintptr_t*)graphic!=graphicType) continue;
        if(fc2vr::handedness::LeftHanded() && drawnCount<drawn.size())drawn[drawnCount++]=uintptr_t(graphic);
        WorldBodyOcclusion(graphic,graphic+0xE0,"holstered weapon");
        if((ours || !visible) && used<16) {
            if(!visible) {
                setVisible(entity,nullptr,1);
                static unsigned reports=0;
                if(reports++<24) LOG("body-holsters-146: restored stowed weapon=%p entity=%p bone=%d",weapon,entity,*(int*)(attachment+0x1C));
            }
            next[used++]={item,weapon,handle,attachment};
        }
        if(matches(returning))returning={};
        if(matches(held))held={};
    }
    fc2vr::stowed_graphics::Publish(drawn);
    hiddenWeapon.store(hiddenCurrent);
    memcpy(proneStowed,nextProne,sizeof proneStowed);
    memcpy(leases,next,sizeof leases); // lost/drawn/dropped ownership never causes a write
}
}
