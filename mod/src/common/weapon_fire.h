#pragma once
#include <cstddef>
#include <cstdint>

namespace fc2vr::weapons {
// Verified Dunia images only. CWeaponFireBulletStrategy::Fire is vtable+20h,
// thiscall void(strategy,pawn), ret 4. It consumes one shell before iterating
// the pellet count. PlayerShot is called inside that loop and is not one shot.
struct BulletFireProfile { std::uint32_t functionRva, vtableRva; };
inline constexpr BulletFireProfile BulletFireGog{0x113630u,0xD987F0u};
inline constexpr BulletFireProfile BulletFireSteam{0x114330u,0xE1EA18u};
inline constexpr unsigned char BulletFirePrologue[]={0x83,0xEC,0x5C,0x53,0x55,0x56};

// The production owner supplies a coherent copy. rig is the current verified
// Ithaca rig identity; generation changes when that gameplay owner is revoked.
struct FireContext {
    std::uintptr_t pawn=0,weapon=0,rig=0;
    std::uint64_t generation=0;
    bool allowed=false,rigVerified=false;
};
inline bool SameFireContext(const FireContext& a,const FireContext& b) {
    return a.allowed && b.allowed && a.rigVerified && b.rigVerified
        && a.pawn && a.weapon && a.rig && a.generation
        && a.pawn==b.pawn && a.weapon==b.weapon && a.rig==b.rig && a.generation==b.generation;
}
struct FireSnapshot {
    std::uint32_t controller=0,properties=0;
    std::int32_t clip=0,jam=0,pellets=0;
};
template<class Reader,class T>
bool ReadFireField(std::uintptr_t base,std::uint32_t offset,T& out,Reader& read) {
    static_assert(sizeof(T)==4,"Dunia fields are 32 bit");
    return base && offset<=UINT32_MAX-(sizeof(T)-1) && base<=UINT32_MAX-offset-(sizeof(T)-1)
        && read(base+offset,&out,sizeof out);
}
template<class Reader>
bool ReadBulletPattern(std::uintptr_t strategy,std::uint32_t& properties,std::int32_t& pellets,Reader& read) {
    return ReadFireField(strategy,0x50,properties,read) && properties
        && ReadFireField(properties,0x214,pellets,read) && pellets>0;
}
template<class Reader>
bool ReadFireSnapshot(std::uintptr_t strategy,std::uintptr_t pawn,std::uintptr_t expectedVtable,
                      const FireContext& context,Reader& read,FireSnapshot& out) {
    out={};
    if(!SameFireContext(context,context) || pawn!=context.pawn
        || !expectedVtable || expectedVtable>UINT32_MAX) return false;
    std::uint32_t table=0,owner=0,currentStrategy=0;
    return ReadFireField(strategy,0,table,read) && table==expectedVtable
        && ReadFireField(strategy,0x40,owner,read) && owner==context.weapon
        && ReadFireField(context.weapon,0x24,out.controller,read) && out.controller
        && ReadFireField(out.controller,0x54,currentStrategy,read) && currentStrategy==strategy
        && ReadFireField(out.controller,0x18,out.jam,read)
        && ReadFireField(out.controller,0x20,out.clip,read)
        && ReadBulletPattern(strategy,out.properties,out.pellets,read);
}

// Observation only: native fire, ammo, damage, animation and script callbacks
// always run exactly once. A failed/dry/jammed attempt cannot arm the VR pump.
// No locks may be held across original(), which can re-enter other mod hooks.
template<class Reader,class Current,class Original,class Confirmed>
bool ObserveBulletFire(std::uintptr_t strategy,std::uintptr_t pawn,std::uintptr_t expectedVtable,
                       Reader read,Current current,Original original,Confirmed confirmed) {
    const FireContext context=current();
    FireSnapshot before;
    const bool eligible=ReadFireSnapshot(strategy,pawn,expectedVtable,context,read,before)
        && before.clip>0 && before.jam==0;
    original();
    if(!eligible) return false;
    const FireContext afterContext=current();
    if(!SameFireContext(context,afterContext)) return false;
    FireSnapshot after;
    if(!ReadFireSnapshot(strategy,pawn,expectedVtable,afterContext,read,after)
        || before.controller!=after.controller || before.properties!=after.properties
        || before.pellets!=after.pellets || after.clip!=before.clip-1
        || !SameFireContext(context,current())) return false;
    confirmed(context);
    return true;
}
}
