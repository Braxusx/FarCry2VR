// Included inside arms. Call only after a successful ammo transaction or an
// explicit condition change, on the same game-owner update as that mutation.
namespace native_jam_plan {
// GOG 1012F040 / Steam 1012FC10: controller thiscall, no stack arguments.
// This is the native probability roll / JammingBullet scheduler. It neither
// transfers ammunition nor starts a reload animation. A failed roll preserves
// any existing planned bullet, exactly as the normal native reload does.
static constexpr uint8_t head[]={
    0x83,0xec,0x10,0x56,0x8b,0xf1,0x8b,0x46,0x04,0x83,0xb8,0xbc,0x00,0x00,0x00,0x02,
    0x0f,0x84,0x8c,0x01,0x00,0x00,0x80,0x7e,0x5a,0x00,0x0f,0x85,0x82,0x01,0x00,0x00,
    0x83,0x7e,0x08,0x00,0x55,0x8d,0x6e,0x08,0x0f,0x84,0x73,0x01,0x00,0x00,
    0x83,0x7e,0x1c,0x00,0x8d,0x4e,0x1c,0x89,0x4c,0x24,0x14,0x7e,0x21};
static constexpr uint8_t decision[]={
    0x33,0xd2,0xb9,0x10,0x27,0x00,0x00,0xf7,0xf1,0x8b,0x4c,0x24,0x10,
    0x8b,0x06,0x50,0x8b,0xda,0x8b,0x11,0x8b,0x52,0x4c,0xff,0xd2};
static constexpr uint8_t tail[]={0x5f,0x5b,0x5d,0x5e,0x83,0xc4,0x10,0xc3};
static bool Matches(uintptr_t at,const uint8_t* expected,size_t n) {
    uint8_t actual[sizeof head];
    return n<=sizeof actual&&fc2vr::diagnostics::CopyReadable(at,actual,n)==n
        &&memcmp(actual,expected,n)==0;
}
}
static bool ReplanNativeJam(uintptr_t weapon) {
    if(!weapon||weapon!=reinterpret_cast<uintptr_t>(g_curWeapon)||!g_pawn||!g_base
       ||LoadingTransition()||!WeaponPresentationAllowed()||!WeaponAttachmentAllowed()
       ||!gameaddr::Verified())return false;
    const int edition=gameaddr::Detect();
    if(edition!=gameaddr::GOG&&edition!=gameaddr::Steam)return false;
    auto read=[](uintptr_t p,void* out,size_t n){return fc2vr::diagnostics::CopyReadable(p,out,n)==n;};
    fc2vr::weapon_test::State before;
    uint32_t inventory=0;int plannedBefore=-1;
    if(!fc2vr::weapon_test::Read(weapon,read,before)||before.jam||before.condition<=0||before.clip<=0
       ||!read(before.controller+8,&inventory,sizeof inventory)||!inventory
       ||!read(before.controller+0x1c,&plannedBefore,sizeof plannedBefore))return false;
    const uintptr_t planner=g_base+(edition==gameaddr::GOG?0x12f040u:0x12fc10u);
    if(planner<g_base||planner>UINT32_MAX-0x1e7u)return false;
    using namespace native_jam_plan;
    if(!Matches(planner,head,sizeof head)||!Matches(planner+0xf3,decision,sizeof decision)
       ||!Matches(planner+0x19f,tail,sizeof tail))return false;
    // Native code may inspect the complete controller / properties record.
    // Readability is rechecked here; lifetime is owned by this game-thread call.
    uint8_t controllerBytes[0x6c],propertyBytes[0xc6];
    if(!read(before.controller,controllerBytes,sizeof controllerBytes)
       ||!read(before.properties,propertyBytes,sizeof propertyBytes))return false;
    using Plan=void (__fastcall*)(void*,void*);
    reinterpret_cast<Plan>(planner)(reinterpret_cast<void*>(before.controller),nullptr);
    fc2vr::weapon_test::State after;int plannedAfter=-1;
    const bool valid=fc2vr::weapon_test::Read(weapon,read,after)&&after.controller==before.controller
        &&after.properties==before.properties&&after.condition==before.condition
        &&after.maximum==before.maximum&&after.clip==before.clip&&after.jam==before.jam
        &&read(after.controller+0x1c,&plannedAfter,sizeof plannedAfter);
    if(valid)LOG("jam-plan-164: weapon=%p condition=%.3f/%.3f clip=%d planned=%d->%d",
        reinterpret_cast<void*>(weapon),after.condition,after.maximum,after.clip,plannedBefore,plannedAfter);
    return valid;
}
