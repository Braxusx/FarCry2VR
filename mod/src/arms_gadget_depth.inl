// Publication proves local hand ownership; render-pass mutation is deferred to
// the same game-thread camera update that already handles body/weapon depth.
struct GadgetDepthEntry { uint8_t* graphics=nullptr;uint8_t* entity=nullptr; };
static GadgetDepthEntry g_gadgetDepth[64];static unsigned g_gadgetDepthNext=0;
static uint8_t* GadgetEntity(uint8_t* gfx) {
    if(!gfx || IsBadReadPtr(gfx+8,4)) return nullptr;
    auto handle=*(uint8_t**)(gfx+8);
    return handle && !IsBadReadPtr(handle+12,4) ? *(uint8_t**)(handle+12) : nullptr;
}
static fc2vr::launchers::Rig HeldLauncherRig(Bone** heldBones=nullptr) {
    auto sk=g_wSkel;
    if(!g_wGfx || !sk || IsBadReadPtr(sk+0x20,16))return fc2vr::launchers::Rig::None;
    const int count=*(int*)(sk+0x2C);
    auto bones=*(Bone**)(sk+0x20);
    if((count!=6 && count!=7 && count!=12)||!bones||IsBadReadPtr(bones,count*sizeof(Bone)))
        return fc2vr::launchers::Rig::None;
    const auto rig=fc2vr::launchers::Model(bones,count);
    if(heldBones && rig!=fc2vr::launchers::Rig::None)*heldBones=bones;
    return rig;
}
static void QueueGadgetDepth(uint8_t* gfx,uint8_t* entity) { // g_cs held
    for(const auto& item:g_gadgetDepth) if(item.graphics==gfx && item.entity==entity) return;
    g_gadgetDepth[g_gadgetDepthNext++%64]={gfx,entity};
}
static bool LocalGadgetAttachment(uint8_t* entity,uint8_t* player) {
    // Direct hand gadgets and exactly one level of their map markers. Recheck
    // the live parent chain so discarded/reused graphics pointers do not qualify.
    for(unsigned level=0;level<2;++level) {
        if(!entity || entity==player || IsBadReadPtr(entity+0x78,4)) return false;
        auto at=*(uint8_t**)(entity+0x78);
        if(!at || IsBadReadPtr(at+0x18,8)) return false;
        auto handle=*(uint8_t**)(at+0x18);
        if(!handle || IsBadReadPtr(handle+12,4)) return false;
        auto parent=*(uint8_t**)(handle+12);
        if(parent==player) {
            const int bone=*(int*)(at+0x1C);
            return bone>=0 && (bone==g_slot[12] || bone==g_slot[20]);
        }
        entity=parent;
    }
    return false;
}
static bool LoadedLauncherRound(uint8_t* parent,int bone) {
    return parent && parent==GadgetEntity(g_wGfx) && fc2vr::launchers::RoundSocket(HeldLauncherRig(),bone);
}
static bool HeldCrossbowRig() {
    if(!CrossbowPresentationEnabled())return false;
    const auto weapon=CurrentWeapon();auto gfx=g_wGfx;auto sk=g_wSkel;
    auto player=GadgetEntity((uint8_t*)g_playerGfx),entity=GadgetEntity(gfx);
    if(!weapon || !player || !entity || entity==player || GadgetEntity((uint8_t*)weapon)!=entity
        || !gfx || sk!=gfx+0xE0 || IsBadReadPtr(sk+0x20,16) || IsBadReadPtr(entity+0x78,4))return false;
    auto attachment=*(uint8_t**)(entity+0x78);
    if(!attachment || IsBadReadPtr(attachment+0x18,8))return false;
    auto handle=*(uint8_t**)(attachment+0x18);
    if(!handle || IsBadReadPtr(handle+12,4) || *(uint8_t**)(handle+12)!=player
        || g_slot[12]<0 || *(int*)(attachment+0x1C)!=g_slot[12])return false;
    const int count=*(int*)(sk+0x2C);auto bones=*(Bone**)(sk+0x20);
    return count==fc2vr::crossbow_attachment::Count && bones && !IsBadReadPtr(bones,count*sizeof(Bone))
        && fc2vr::crossbow_attachment::Model(bones,count) && weapon==CurrentWeapon()
        && gfx==g_wGfx && sk==g_wSkel && GadgetEntity(gfx)==entity;
}
static bool AttachedBolt(uint8_t* graphics,uint8_t* parent,int bone) {
    if(!graphics || !parent || bone!=fc2vr::crossbow_attachment::Socket)return false;
    if(IsBadReadPtr(graphics+0x100,16))return false;
    auto bones=*(Bone**)(graphics+0x100);const int count=*(int*)(graphics+0x10C);
    if(count!=1 || !bones || IsBadReadPtr(bones,sizeof(Bone)) || !fc2vr::crossbow_attachment::ArrowModel(bones,count))return false;
    auto entity=GadgetEntity(graphics);
    if(!entity || entity==parent || IsBadReadPtr(entity+0x78,4))return false;
    auto attachment=*(uint8_t**)(entity+0x78);
    if(!attachment || IsBadReadPtr(attachment+0x18,8))return false;
    auto handle=*(uint8_t**)(attachment+0x18);
    return handle && !IsBadReadPtr(handle+12,4) && *(uint8_t**)(handle+12)==parent
        && *(int*)(attachment+0x1C)==bone && GadgetEntity(graphics)==entity;
}
static bool LoadedCrossbowRound(uint8_t* graphics,uint8_t* parent,int bone) {
    return CrossbowPresentationEnabled() && parent && parent==GadgetEntity(g_wGfx)
        && HeldCrossbowRig() && AttachedBolt(graphics,parent,bone);
}
// Native animation supplies the bolt on pickup and button reload. A manual
// inventory transfer can leave that attachment hidden or altogether absent.
static bool VisibleCrossbowRound(uint8_t* parent) {
    GadgetDepthEntry entries[64];
    Lock();memcpy(entries,g_gadgetDepth,sizeof entries);Unlock();
    for(const auto& item:entries) {
        if(!item.graphics || GadgetEntity(item.graphics)!=item.entity || !item.entity
            || IsBadReadPtr(item.entity+0x70,4) || !(*(uint32_t*)(item.entity+0x70)&0x100))continue;
        if(LoadedCrossbowRound(item.graphics,parent,fc2vr::crossbow_attachment::Socket))return true;
    }
    return false;
}
static void UpdateGadgetDepth() {
    if(!g_nearViewport) return;
    auto player=GadgetEntity((uint8_t*)g_playerGfx);if(!player) return;
    GadgetDepthEntry entries[64];Lock();memcpy(entries,g_gadgetDepth,sizeof entries);Unlock();
    for(const auto& item:entries) {
        if(!item.graphics || GadgetEntity(item.graphics)!=item.entity || !LocalGadgetAttachment(item.entity,player)) continue;
        WorldBodyOcclusion(item.graphics,item.graphics+0xE0,"hand gadget/marker");
    }
}
