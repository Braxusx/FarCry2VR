static std::atomic<uintptr_t> g_driverAnimationSeat{0};
bool DriverSidearmAnimating(uintptr_t vehicle) {
    return vehicle && vehicle==g_driverAnimationSeat.load();
}
static void DriverSidearmTick(void* localPawn,bool allowed) {
    using namespace fc2vr::driving_sidearm;
    using fc2vr::dunia::Crc;
    static void* pawn=nullptr;
    static uintptr_t vehicle=0,shotWeapon=0,trackedWeapon=0;
    static bool reloading=false,fireArmed=false;
    static uint64_t holsterUntil=0;
    if(pawn!=localPawn || !localPawn || localPawn!=g_pawn) {
        g_driverAnimationSeat.store(0);
        holsterUntil=0;
        pawn=localPawn;vehicle=shotWeapon=trackedWeapon=0;reloading=fireArmed=false;
        return;
    }
    uintptr_t currentVehicle=0;
    const unsigned actions=allowed?controls::DriverSidearmInput(localPawn,currentVehicle):0;
    const bool held=(actions&fc2vr::driving_sidearm::Held)!=0;
    if(!vehicle && !held) {
        if(!allowed || (!g_curWeapon && GetTickCount64()>=holsterUntil) ||
            g_driverAnimationSeat.load()!=controls::DriverSidearmSeat())
            g_driverAnimationSeat.store(0);
        return;
    }
    if(vehicle && (!held || vehicle!=currentVehicle)) {
        if(shotWeapon) PawnPost(Crc("stopshooting"));
        PawnPost(Crc("vr_driver_holster"));
        holsterUntil=GetTickCount64()+350;
        vehicle=shotWeapon=trackedWeapon=0;reloading=fireArmed=false;
    }
    if(!held) return;
    if(!vehicle) {
        g_driverAnimationSeat.store(currentVehicle);
        PawnPost(Crc("vr_driver_draw"));
        vehicle=currentVehicle;
        LOG("driver sidearm: local driver draw requested");
    }
    const auto equipped=EquippedWeapon();
    const bool sidearm=equipped.kind==fc2vr::weapons::Kind::Other && equipped.owner
        && equipped.owner==reinterpret_cast<uintptr_t>(g_curWeapon) && DriverHasSecondary(localPawn,equipped.owner);
    Lock();
    const bool tracked=sidearm && g_shotValid && !g_shotSynth && g_shotWeapon==g_curWeapon
        && xr::InputCurrent(g_shotSource,1);
    Unlock();
    if(trackedWeapon!=equipped.owner) fireArmed=false;
    trackedWeapon=equipped.owner;
    const bool reload=sidearm && (actions&Reload);
    if(!tracked || reload || ReloadActive() || ((actions&Fire) && !FilterManualPistolTrigger(255))) fireArmed=false;
    else if(actions&TriggerNeutral) fireArmed=true;
    const bool fire=fireArmed && (actions&Fire);
    if(shotWeapon && (!fire || shotWeapon!=equipped.owner)) {
        PawnPost(Crc("stopshooting"));shotWeapon=0;
    }
    if(reload && !reloading && !PistolReloadButton()) PawnPost(Crc("reload"));
    if(fire && !shotWeapon) {
        PawnPost(Crc("startshooting"));shotWeapon=equipped.owner;
    }
    reloading=reload;
}
