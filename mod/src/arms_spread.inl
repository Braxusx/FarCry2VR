// Native Far Cry 2 standing, crouching and aimed spread selection.
using SpreadProfileFn = void* (__fastcall*)(uint8_t*, void*, void*);
static SpreadProfileFn o_SpreadProfile = nullptr;
static thread_local void* g_spreadShot = nullptr;
static void* TrackedSpread(uint8_t* strategy, void* pawn, void* selected) {
    const bool driver=controls::DrivingSidearm();
    if (!selected || !pawn || pawn != g_pawn || (!controls::NormalControls() && !driver) || controls::MountedWeapon()) return selected;
    void* weapon = *reinterpret_cast<void**>(strategy + 0x40);
    if ((!controls::SupportingWeapon(weapon) && !driver) || weapon != g_curWeapon) return selected;
    Lock();
    const auto source = g_shotSource;
    const bool tracked = g_shotValid && g_shotWeapon == weapon;
    Unlock();
    if (!tracked || !xr::InputCurrent(source, 0) || !xr::InputCurrent(source, 1)) return selected;
    const auto tuning = *reinterpret_cast<uintptr_t*>(strategy + 0x50);
    const auto profile = fc2vr::accuracy::SupportedProfile(tuning, reinterpret_cast<uintptr_t>(selected));
    return reinterpret_cast<void*>(profile);
}

static void* __fastcall Hook_SpreadProfile(uint8_t* strategy, void* edx, void* pawn) {
    void* native = o_SpreadProfile(strategy, edx, pawn);
    void* applied = TrackedSpread(strategy, pawn, native);
    if (g_spreadShot == strategy && native) {
        const auto tuning = *reinterpret_cast<uintptr_t*>(strategy + 0x50);
        DLOG("VR shot spread: native=%03x applied=%03x", unsigned(reinterpret_cast<uintptr_t>(native) - tuning),
             unsigned(reinterpret_cast<uintptr_t>(applied) - tuning));
    }
    return applied;
}

static bool InstallSpreadProfile(uintptr_t base, PatchFn patch) {
    if (!gameaddr::Verified()) return false;
    const uintptr_t at = base + (gameaddr::Detect() == gameaddr::Steam ? 0x10ec30 : 0x10df00);
    const uint8_t entry[] = {0x56,0x8b,0x74,0x24,0x08,0x57};
    // Both retail selectors read tuning at +0x50 and return these same
    // stance-specific profiles. Leave a replacement selector to its owner.
    const uint8_t jump[] = {0x8b,0x47,0x50,0x5f,0x05,0xe4,0x03,0,0,0x5e,0xc2,0x04,0};
    const uint8_t aimed[] = {0x5f,0x05,0x78,0x03,0,0,0x5e,0xc2,0x04,0,0x5f,0x05,0x0c,0x03,0,0};
    const uint8_t hip[] = {0x5f,0x05,0xa0,0x02,0,0,0x5e,0xc2,0x04,0,0x5f,0x05,0x34,0x02,0,0};
    if (std::memcmp(reinterpret_cast<void*>(at + 0x13), jump, sizeof jump) ||
        std::memcmp(reinterpret_cast<void*>(at + 0x55), aimed, sizeof aimed) ||
        std::memcmp(reinterpret_cast<void*>(at + 0x7c), hip, sizeof hip)) return false;
    return patch(at, entry, sizeof entry, (void*)&Hook_SpreadProfile, (void**)&o_SpreadProfile);
}
