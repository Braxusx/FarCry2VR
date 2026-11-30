// Included inside arms::weapon_testing. The caller owns stable, on-foot game
// update context and the explicit testing opt-in. Replenish only loose ammo;
// native firing, reload debit, clip state, wear and jam rules remain authoritative.
struct TestReservePool {uint32_t collection=0,entries=0,pool=0,key=0;int count=0,maximum=0;uint8_t infinite=0;};
static bool ReadTestReservePool(const State& weapon,uintptr_t expectedVtable,TestReservePool& out) {
    out={};auto read=[](uintptr_t p,void* v,size_t n){return fc2vr::diagnostics::CopyReadable(p,v,n)==n;};
    uint32_t size=0;
    if(!read(weapon.controller+8,&out.collection,4)||out.collection<0x10000||(out.collection&3)
       ||out.collection>UINT32_MAX-8||!read(out.collection,&out.entries,4)
       ||!read(out.collection+4,&size,4)||size==0||size>256||out.entries<0x10000||(out.entries&3)
       ||out.entries>UINT32_MAX-size*4||!read(weapon.properties+0x88,&out.key,4)||!out.key)return false;
    // Native lookup reads every item key, then calls the matched item's type
    // metadata function. Validate that path before entering the native wrapper.
    for(uint32_t i=0;i<size;++i) {
        uint32_t item=0,key=0;
        if(!read(out.entries+i*4,&item,4)||item<0x10000||(item&3)||item>UINT32_MAX-0x20
           ||!read(item+0x0c,&key,4))return false;
        if(key!=out.key)continue;
        uint32_t vtable=0;int reserved=0;
        if(out.pool||!read(item,&vtable,4)||vtable!=expectedVtable
           ||!read(item+0x10,&reserved,4)||reserved<0||reserved>100000
           ||!read(item+0x14,&out.count,4)||!read(item+0x18,&out.maximum,4)
           ||!read(item+0x1c,&out.infinite,1)||out.maximum<=0||out.maximum>100000
           ||out.count<0||out.count>out.maximum||out.infinite>1)return false;
        out.pool=item;
    }
    return out.pool!=0;
}
static bool SameTestWeaponState(const State& a,const State& b) {
    return a.controller==b.controller&&a.properties==b.properties&&a.condition==b.condition
        &&a.maximum==b.maximum&&a.clip==b.clip&&a.jam==b.jam;
}
static int RefillTestReserve(uintptr_t weapon,const State& before) {
    if(!g_base||!gameaddr::Verified())return -1;
    const int build=gameaddr::Detect();if(build!=gameaddr::GOG&&build!=gameaddr::Steam)return -1;
    const bool gog=build==gameaddr::GOG;
    const uintptr_t addRva=gog?0x18B850:0x18D9A0,getRva=gog?0x18BBF0:0x18DD40;
    const uintptr_t vtableRva=gog?0xD9ACB0:0xE20FA0;
    if(g_base>UINT32_MAX-vtableRva)return -1;
    auto read=[](uintptr_t p,void* out,size_t n){return fc2vr::diagnostics::CopyReadable(p,out,n)==n;};
    State current;TestReservePool pool;
    if(!Read(weapon,read,current)||!SameTestWeaponState(current,before)
       ||!ReadTestReservePool(current,g_base+vtableRva,pool))return -1;
    const uint8_t addPrefix[]={0x83,0xec,0x0c,0x53,0x8b,0xd9,0x8b,0x03,0x85,0xc0,0x56,0x57,0x75,0x09,
        0x5f,0x5e,0x5b,0x83,0xc4,0x0c,0xc2,0x0c,0x00,0x8b,0x7c,0x24,0x1c,0x51,0x8b,0x0f,
        0x89,0x44,0x24,0x18,0x8b,0xc4,0x89,0x08,0x8d,0x4c,0x24,0x10};
    const uint8_t getPrefix[]={0x8b,0x01,0x83,0xec,0x0c,0x85,0xc0,0x74,0x4d,0x51,0x8b,0x4c,0x24,0x14,
        0x8b,0x11,0x89,0x44,0x24,0x0c,0x8b,0xc4,0x8d,0x4c,0x24,0x04,0x89,0x10};
    uint8_t addBytes[sizeof addPrefix],getBytes[sizeof getPrefix];
    if(!read(g_base+addRva,addBytes,sizeof addBytes)||memcmp(addBytes,addPrefix,sizeof addBytes)
       ||!read(g_base+getRva,getBytes,sizeof getBytes)||memcmp(getBytes,getPrefix,sizeof getBytes))return -1;
    using Query=int (__fastcall*)(void*,void*,const void*);
    using Add=int (__fastcall*)(void*,void*,const void*,int,bool);
    const auto get=reinterpret_cast<Query>(g_base+getRva);
    auto* owner=reinterpret_cast<void*>(uintptr_t(current.controller)+8);
    const auto* key=reinterpret_cast<const void*>(uintptr_t(current.properties)+0x88);
    const int available=get(owner,nullptr,key);
    if(available<0||available>pool.maximum||(!pool.infinite&&available!=pool.count))return -1;
    // Do not toggle existing infinity flags. A healthy native pool can begin
    // at zero; the native add path supplies reserve while preserving magazine.
    if(pool.count<pool.maximum)reinterpret_cast<Add>(g_base+addRva)(owner,nullptr,key,9999,false);
    State after;TestReservePool next;
    if(!Read(weapon,read,after)||!SameTestWeaponState(before,after)
       ||!ReadTestReservePool(after,g_base+vtableRva,next)||next.pool!=pool.pool
       ||next.collection!=pool.collection||next.entries!=pool.entries||next.key!=pool.key
       ||next.maximum!=pool.maximum||next.infinite!=pool.infinite||next.count<pool.count)return -1;
    const int result=get(owner,nullptr,key);
    return result>=0&&result<=next.maximum&&(next.infinite||result==next.count)?result:-1;
}
