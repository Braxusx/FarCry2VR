// UnlimitedReliability freezes wear in the retail game. A worn pickup can
// still have a scheduled or active jam. Respect the same live profile setting
// at both native jam decisions for the weapon in the player's inventory slot.
namespace no_jam {
using BeforeFire = bool (__fastcall*)(uint8_t*,void*,void*);
using FlameTick = void (__fastcall*)(uint8_t*,void*,void*);
using Complete = void (__fastcall*)(void*,void*);
static BeforeFire beforeFire=nullptr;
static FlameTick flameTick=nullptr;
static Complete complete=nullptr;
static std::atomic<uint8_t**> profileSlot{nullptr};

static bool Enabled() {
    const auto slot=profileSlot.load(std::memory_order_acquire);
    const auto profile=slot?*slot:nullptr;
    return profile && *reinterpret_cast<const uint32_t*>(profile+0x9c)!=0;
}

static bool __fastcall CheckFire(uint8_t* controller,void* edx,void* shooter) {
    const void* weapon=g_curWeapon;
    if(weapon && Enabled() && *reinterpret_cast<void**>(controller)==weapon) {
        // The native controller compares the planned round to the clip before
        // firing. -1 is the unscheduled value used by native jam completion.
        *reinterpret_cast<int*>(controller+0x1c)=-1;
    }
    return beforeFire(controller,edx,shooter);
}

static void __fastcall TickFlame(uint8_t* strategy,void* edx,void* shooter) {
    const void* weapon=g_curWeapon;
    if(weapon && Enabled() && *reinterpret_cast<void**>(strategy+0x40)==weapon) {
        // This strategy counts down separately. Its caller stops firing at
        // exactly zero and continues normally with a negative countdown.
        *reinterpret_cast<int*>(strategy+0x64)=-1;
        return;
    }
    flameTick(strategy,edx,shooter);
}

static void ResumeHeld() {
    if(!Enabled() || !g_curWeapon) return;
    const auto weapon=reinterpret_cast<uintptr_t>(g_curWeapon);
    auto read=[](uintptr_t p,void* dst,size_t n){return fc2vr::diagnostics::CopyReadable(p,dst,n)==n;};
    if(!fc2vr::weapons::ReadJammed(weapon,read)) return;
    fc2vr::weapon_test::State state;
    if(!fc2vr::weapon_test::Read(weapon,read,state) || state.condition<=0 || state.jam<=0) return;
    // A jam can already exist in a save. Advance its original completion on
    // the game thread so the weapon and its animation both receive the event.
    complete(reinterpret_cast<void*>(state.controller),nullptr);
}

static void Install(uintptr_t base,bool known,PatchFn patch) {
    if(!known || !g_jamSupported) return;
    const bool gog=gameaddr::Detect()==gameaddr::GOG;
    const auto wear=base+(gog?0x12f9d0u:0x1305a0u);
    const auto gate=base+(gog?0x12f800u:0x1303d0u);
    const auto flame=base+(gog?0x19fee0u:0x1a2250u);
    const auto clear=base+(gog?0x130ba0u:0x131770u);
    static constexpr uint8_t load[]={0x51,0xa1};
    static constexpr uint8_t profileCheck[]={0x83,0xb8,0x9c,0,0,0,0,0x56,0x8b,0xf1,0x75,0x2e};
    static constexpr uint8_t gateHead[]={0x51,0x53,0x55,0x56,0x57,0x8b,0xf9,0x8b,0x47,4,0x83,0xb8,0xbc,0,0,0,2};
    static constexpr uint8_t compareRound[]={0x8b,0x47,0x1c,0x39,0x47,0x20};
    static constexpr uint8_t flameHead[]={0x56,0x8b,0xf1,0x8b,0x46,0x64,0x85,0xc0,0x57,0x0f,0x8e,0x86,0,0,0};
    static constexpr uint8_t clearHead[]={0x0f,0x57,0xc0,0x83,0xec,0x34,0x53,0x55,0x56,0x8b,0xf1};
    using native_jam_plan::Matches;
    if(!Matches(wear,load,sizeof load) || !Matches(wear+6,profileCheck,sizeof profileCheck)
        || !Matches(gate,gateHead,sizeof gateHead) || !Matches(gate+0x5f,compareRound,sizeof compareRound)
        || !Matches(flame,flameHead,sizeof flameHead)) return;
    // When physical clearing owns the entry, reuse its original trampoline.
    if(physical_unjam::original) complete=physical_unjam::original;
    else if(Matches(clear,clearHead,sizeof clearHead)) complete=reinterpret_cast<Complete>(clear);
    else return;
    uint8_t** slot=nullptr;
    memcpy(&slot,reinterpret_cast<const void*>(wear+2),sizeof slot);
    if(!slot || IsBadReadPtr(slot,sizeof *slot)) return;
    const bool regular=patch(gate,gateHead,7,reinterpret_cast<void*>(&CheckFire),reinterpret_cast<void**>(&beforeFire));
    const bool managed=regular && patch(flame,flameHead,6,reinterpret_cast<void*>(&TickFlame),reinterpret_cast<void**>(&flameTick));
    if(managed) profileSlot.store(slot,std::memory_order_release);
    LOG("weapons: No Gun Jam profile support regular=%d strategy=%d",regular,managed);
}
}
